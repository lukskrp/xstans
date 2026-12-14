// SPDX-License-Identifier: MIT
//
// Fixed-capacity circular audit ring for xstans-cap decisions (std-only).

use std::collections::VecDeque;

pub const AUDIT_RING_CAPACITY: usize = 256;

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub struct XstansCapAuditEntry {
    pub timestamp_ms: u64,
    pub client_uid: u32,
    pub client_pid: u32,
    pub cap_id: u32,
    pub target_object_id: u64,
    pub verdict: u8,
    pub reason: u8,
    pub pad0: u16,
}

pub struct AuditRing {
    entries: VecDeque<XstansCapAuditEntry>,
}

impl Default for AuditRing {
    fn default() -> Self {
        Self {
            entries: VecDeque::with_capacity(AUDIT_RING_CAPACITY),
        }
    }
}

impl AuditRing {
    pub fn push(&mut self, entry: XstansCapAuditEntry) {
        if self.entries.len() == AUDIT_RING_CAPACITY {
            self.entries.pop_front();
        }
        self.entries.push_back(entry);
    }

    pub fn copy_out(&self, out: &mut [XstansCapAuditEntry]) -> usize {
        let count = self.entries.len().min(out.len());
        let start = self.entries.len().saturating_sub(count);
        for (dst, src) in out.iter_mut().take(count).zip(self.entries.iter().skip(start)) {
            *dst = *src;
        }
        count
    }

    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.entries.len()
    }
}
