//! Physical paper and margins used by both Word and Excel.
use crate::{Result, invalid};
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Paper {
    A3,
    A4,
    A5,
    Letter,
    Legal,
}

impl Paper {
    /// Width and height in mm, and the SpreadsheetML paperSize code.
    pub(crate) fn dimensions(self) -> (f64, f64, u8) {
        match self {
            Self::A3 => (297., 420., 8),
            Self::A4 => (210., 297., 9),
            Self::A5 => (148., 210., 11),
            Self::Letter => (215.9, 279.4, 1),
            Self::Legal => (215.9, 355.6, 5),
        }
    }
}

#[derive(Debug, Clone, Copy, Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Orientation {
    Portrait,
    Landscape,
}

#[derive(Debug, Clone, Copy, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct Margins {
    pub top: f64,
    pub right: f64,
    pub bottom: f64,
    pub left: f64,
}
impl Margins {
    pub(crate) fn validate(&self, w: f64, h: f64) -> Result<()> {
        if [self.top, self.right, self.bottom, self.left]
            .iter()
            .any(|v| !v.is_finite() || *v < 0.)
            || w - self.left - self.right < 1.
            || h - self.top - self.bottom < 1.
        {
            return Err(invalid(
                "margins must leave at least 1 mm of printable area",
            ));
        }
        Ok(())
    }
}
