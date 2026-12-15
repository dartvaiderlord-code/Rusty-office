//! Versioned recovery files. The index is the directory itself, so a failed
//! metadata write cannot orphan a valid backup. No timestamps from the source
//! filesystem are relied on to order writes.
use crate::{Error, Result, Session, invalid, package};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::fs::{self, File};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

const KEEP: usize = 10;

pub(crate) fn digest(data: &[u8]) -> String {
    use std::fmt::Write as _;
    let mut hash = String::with_capacity(64);
    for b in Sha256::digest(data) {
        write!(hash, "{b:02x}").unwrap();
    }
    hash
}

#[derive(Clone, Copy, PartialEq, Eq, Debug, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Kind {
    Backup,
    Saved,
    Draft,
}

#[derive(Debug, Clone, Serialize)]
pub struct Version {
    pub id: String,
    pub kind: Kind,
    pub timestamp_ms: u64,
    pub size: u64,
    pub sha256: String,
}

/// Store next to a named file, or in a dedicated application-private directory.
#[derive(Debug, Clone)]
pub struct Recovery {
    directory: PathBuf,
}

fn private_directory(path: &Path) -> Result<()> {
    #[cfg(unix)]
    let created = {
        use std::os::unix::fs::DirBuilderExt;
        fs::DirBuilder::new().mode(0o700).create(path)
    };
    #[cfg(not(unix))]
    let created = fs::create_dir(path);
    match created {
        Ok(()) => sync_parent(path)?,
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => (),
        Err(e) => return Err(e.into()),
    }
    if !fs::symlink_metadata(path)?.is_dir() {
        return Err(invalid("unsafe recovery directory"));
    }
    Ok(())
}

pub(crate) fn sync_parent(path: &Path) -> Result<()> {
    #[cfg(unix)]
    File::open(
        path.parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or(Path::new(".")),
    )?
    .sync_all()?;
    #[cfg(not(unix))]
    let _ = path;
    Ok(())
}

impl Recovery {
    pub fn for_path(path: impl AsRef<Path>) -> Result<Self> {
        let path = path.as_ref();
        let name = path
            .file_name()
            .ok_or_else(|| invalid("missing file name"))?;
        let key = digest(name.as_encoded_bytes());
        Ok(Self {
            directory: path.with_file_name(".rusty-office").join(key),
        })
    }

    /// The parent must exist. Use a separate directory per document.
    pub fn in_directory(path: impl Into<PathBuf>) -> Self {
        Self {
            directory: path.into(),
        }
    }

    pub fn directory(&self) -> &Path {
        &self.directory
    }

    fn lock(&self) -> Result<File> {
        let parent = self
            .directory
            .parent()
            .ok_or_else(|| invalid("missing recovery parent"))?;
        if parent.file_name().is_some_and(|p| p == ".rusty-office") {
            private_directory(parent)?;
        }
        private_directory(&self.directory)?;
        let name = self.directory.join("lock");
        if fs::symlink_metadata(&name).is_ok_and(|m| !m.is_file()) {
            return Err(invalid("invalid recovery lock"));
        }
        let lock = File::options()
            .write(true)
            .create(true)
            .truncate(false)
            .open(name)?;
        lock.lock()?;
        Ok(lock)
    }

    fn exists(&self) -> Result<bool> {
        let parent = self
            .directory
            .parent()
            .filter(|p| p.file_name().is_some_and(|name| name == ".rusty-office"));
        for path in parent.into_iter().chain([self.directory.as_path()]) {
            match fs::symlink_metadata(path) {
                Ok(metadata) if metadata.is_dir() => (),
                Ok(_) => return Err(invalid("unsafe recovery directory")),
                Err(error) if error.kind() == std::io::ErrorKind::NotFound => return Ok(false),
                Err(error) => return Err(error.into()),
            }
        }
        Ok(true)
    }

    /// List newest first. Only well-formed regular files can be selected.
    pub fn versions(&self) -> Result<Vec<Version>> {
        let mut versions = Vec::new();
        if !self.exists()? {
            return Ok(versions);
        }
        for entry in fs::read_dir(&self.directory)? {
            let entry = entry?;
            if !entry.file_type()?.is_file() {
                continue;
            }
            let Ok(id) = entry.file_name().into_string() else {
                continue;
            };
            let Some((base, ext)) = id.rsplit_once('.') else {
                continue;
            };
            let kind = match ext {
                "backup" => Kind::Backup,
                "saved" => Kind::Saved,
                "draft" => Kind::Draft,
                _ => continue,
            };
            let Some((ms, hash)) = base.split_once('-') else {
                continue;
            };
            if hash.len() != 64 || !hash.bytes().all(|c| c.is_ascii_hexdigit()) {
                continue;
            }
            let Ok(timestamp_ms) = ms.parse() else {
                continue;
            };
            versions.push(Version {
                timestamp_ms,
                sha256: hash.to_owned(),
                kind,
                id,
                size: entry.metadata()?.len(),
            });
        }
        versions.sort_by_key(|v| std::cmp::Reverse(v.timestamp_ms));
        Ok(versions)
    }

    fn snapshot(&self, bytes: &[u8], kind: Kind) -> Result<String> {
        let hash = digest(bytes);
        let versions = self.versions()?;
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_millis() as u64;
        let stamp = now.max(
            versions
                .first()
                .map_or(0, |v| v.timestamp_ms.saturating_add(1)),
        );
        let (ext, keep) = match kind {
            Kind::Draft => ("draft", KEEP),
            Kind::Backup => ("backup", KEEP),
            Kind::Saved => ("saved", 2),
        };
        let id = format!("{stamp}-{hash}.{ext}");
        let mut tmp = tempfile::NamedTempFile::new_in(&self.directory)?;
        tmp.write_all(bytes)?;
        tmp.as_file().sync_all()?;
        let path = self.directory.join(&id);
        tmp.persist_noclobber(&path)
            .map_err(|e| Error::Io(e.error))?;
        sync_parent(&path)?;
        // A failed prune must never prevent recovery or make a committed save look failed.
        for old in versions.iter().filter(|v| v.kind == kind).skip(keep - 1) {
            let _ = fs::remove_file(self.directory.join(&old.id));
        }
        Ok(id)
    }

    /// Copy the current session to a separate, per-document backup directory.
    /// This does not rebind the document or modify the source file.
    pub fn backup(&self, document: &Session) -> Result<String> {
        let _lock = self.lock()?;
        self.snapshot(document.bytes(), Kind::Backup)
    }

    pub fn checkpoint(&self, bytes: &[u8]) -> Result<String> {
        package::check_size(bytes.len())?;
        let _lock = self.lock()?;
        self.snapshot(bytes, Kind::Draft)
    }

    /// Recover into memory. Neither the destination nor the backup is modified.
    pub fn recover(&self, id: &str) -> Result<Session> {
        let version = self
            .versions()?
            .into_iter()
            .find(|v| v.id == id)
            .ok_or_else(|| invalid("unknown recovery version"))?;
        self.open_version(&version)
    }

    fn open_version(&self, version: &Version) -> Result<Session> {
        let bytes = package::read_file(&self.directory.join(&version.id))?;
        if digest(&bytes) != version.sha256 {
            return Err(invalid("backup checksum mismatch"));
        }
        Session::from_bytes(bytes)
    }

    pub fn latest(&self) -> Result<Session> {
        for version in self.versions()? {
            if let Ok(doc) = self.open_version(&version) {
                return Ok(doc);
            }
        }
        Err(invalid("no intact recovery version"))
    }

    /// Compare the disk revision while holding the same lock as other saves.
    /// Always back up the bytes currently on disk, even if they are damaged.
    pub(crate) fn publish(&self, path: &Path, bytes: &[u8], expected: Option<&str>) -> Result<()> {
        let _lock = self.lock()?;
        match fs::symlink_metadata(path) {
            Ok(m) if !m.is_file() => return Err(invalid("destination is not a regular file")),
            Ok(_) => {
                let old = package::read_file(path)?;
                if expected.is_some_and(|h| h != digest(&old)) {
                    return Err(Error::Conflict);
                }
                if old == bytes {
                    self.snapshot(bytes, Kind::Saved)?;
                    return Ok(());
                }
                self.snapshot(&old, Kind::Backup)?;
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => (),
            Err(e) => return Err(e.into()),
        }
        // Keep a full copy on first save, too. Failure to publish the user
        // file still leaves the intended contents available for recovery.
        self.snapshot(bytes, Kind::Saved)?;
        package::atomic_write(path, bytes)?;
        sync_parent(path)
    }
}
