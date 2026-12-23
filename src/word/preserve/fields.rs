//! An editor may see one continuous string even when Word stores the middle
//! inside a PAGE, DATE or REF field. Use the original result as an immutable
//! anchor. Never patch the field instruction or try to evaluate it here.
use super::{Formatting, Node, Patch, Result, invalid, segment};
use std::ops::Range;

pub(super) fn ranges(ns: &str, p: Node<'_, '_>) -> Result<Vec<Range<usize>>> {
    let mut ranges = Vec::new();
    let mut depth = 0usize;
    let mut start = 0;
    let mut separated = false;
    for n in p.descendants().filter(Node::is_element) {
        if n.tag_name().namespace() != Some(ns) {
            continue;
        }
        match n.tag_name().name() {
            "fldSimple" => {
                if depth != 0 || n.parent() != Some(p) {
                    return Err(invalid("nested or nonstandard simple Word field"));
                }
                ranges.push(n.range());
            }
            "fldChar" => {
                if !n
                    .parent()
                    .is_some_and(|r| r.has_tag_name((ns, "r")) && r.parent() == Some(p))
                {
                    return Err(invalid("unsupported Word field marker"));
                }
                match n.attribute((ns, "fldCharType")) {
                    Some("begin") => {
                        if depth == 0 {
                            start = n.range().start;
                            separated = false;
                        }
                        depth += 1;
                    }
                    Some("separate") if depth > 1 => (),
                    Some("separate") if depth == 1 && !separated => separated = true,
                    Some("end") if depth > 0 => {
                        depth -= 1;
                        if depth == 0 {
                            if !separated {
                                return Err(invalid("Word field without a result separator"));
                            }
                            ranges.push(start..n.range().end);
                        }
                    }
                    _ => return Err(invalid("ambiguous Word field boundaries")),
                }
            }
            "instrText" if depth == 0 => return Err(invalid("unbounded Word field instruction")),
            _ => (),
        }
    }
    if depth != 0 {
        return Err(invalid("incomplete Word field"));
    }
    Ok(ranges)
}

pub(super) fn locks(nodes: &[Node<'_, '_>], mut fields: &[Range<usize>]) -> Result<Vec<bool>> {
    let mut locked = vec![false; nodes.len()];
    let mut found = false;
    for (n, flag) in nodes.iter().zip(&mut locked) {
        while fields.first().is_some_and(|r| r.end <= n.range().start) {
            if !found {
                return Err(invalid("Word field without a visible result"));
            }
            fields = &fields[1..];
            found = false;
        }
        if fields.first().is_some_and(|r| r.contains(&n.range().start)) {
            found = true;
            *flag = true;
        }
    }
    if fields.len() > usize::from(found) || (!locked.is_empty() && locked.iter().all(|v| *v)) {
        return Err(invalid(
            "expected visible Word field results and editable text",
        ));
    }
    Ok(locked)
}

pub(super) fn check_spans(
    nodes: &[Node<'_, '_>],
    locked: &[bool],
    change: &Formatting<'_>,
) -> Result<()> {
    let mut start = 0;
    for (node, protected) in nodes.iter().zip(locked) {
        let end = start + super::format::length(*node);
        if *protected {
            let at = change.spans.partition_point(|span| span.end <= start);
            if change.spans.get(at).is_some_and(|span| span.start < end) {
                return Err(invalid("cannot format the result of a Word field"));
            }
        }
        start = end;
    }
    Ok(())
}

pub(super) fn patch(
    xml: &str,
    mut nodes: &[Node<'_, '_>],
    mut locked: &[bool],
    mut old: &str,
    mut new: &str,
    out: &mut Vec<Patch>,
    budget: &mut usize,
) -> Result<()> {
    if old == new {
        return Ok(());
    }
    if !locked.contains(&true) {
        return segment(xml, nodes, old, new, out);
    }
    // Compute once so repeated fields in a large paragraph stay linear.
    let suffix = old
        .bytes()
        .rev()
        .zip(new.bytes().rev())
        .take_while(|(a, b)| a == b)
        .count();
    let bytes = |nodes: &[Node<'_, '_>]| -> usize {
        nodes
            .iter()
            .map(|n| {
                if n.tag_name().name() == "tab" {
                    1
                } else {
                    n.text().unwrap_or_default().len()
                }
            })
            .sum()
    };
    while let Some(left) = locked.iter().position(|v| *v) {
        let right = left + locked[left..].iter().take_while(|v| **v).count();
        let size = bytes(&nodes[..left]);
        let end = size + bytes(&nodes[left..right]);
        let anchor = &old[size..end];
        let unchanged_tail = old.len() - size <= suffix.min(new.len());
        let at = if left == 0 {
            0
        } else if right == nodes.len() {
            new.len().saturating_sub(anchor.len())
        } else if new.starts_with(&old[..end]) {
            if unchanged_tail && new.len() != old.len() {
                return Err(invalid("ambiguous Word field result"));
            }
            size
        } else if unchanged_tail {
            new.len() - (old.len() - size)
        } else {
            // Both sides changed. Require an unambiguous original cache in
            // this fragment and bound total search work for repeated fields.
            *budget = budget
                .checked_sub(new.len())
                .ok_or_else(|| invalid("field match limit exceeded"))?;
            let at = new
                .find(anchor)
                .ok_or_else(|| invalid("cannot edit the result of a Word field"))?;
            if new.rfind(anchor) != Some(at) {
                return Err(invalid("ambiguous Word field result"));
            }
            at
        };
        if new.get(at..at + anchor.len()) != Some(anchor) {
            return Err(invalid("cannot edit the result of a Word field"));
        }
        segment(xml, &nodes[..left], &old[..size], &new[..at], out)?;
        nodes = &nodes[right..];
        locked = &locked[right..];
        old = &old[end..];
        new = &new[at + anchor.len()..];
    }
    segment(xml, nodes, old, new, out)
}
