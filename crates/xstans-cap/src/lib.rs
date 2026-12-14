// SPDX-License-Identifier: MIT
//
// xstans-cap: Default-isolated, opt-in inter-app display capability broker (ABI v3).
// Zero external crate dependencies (std-only) for deterministic offline Nix builds.

#![deny(unsafe_op_in_unsafe_fn)]

mod audit;
mod policy;

use std::collections::HashMap;
use std::ffi::{c_char, CStr};
use std::panic::{self, AssertUnwindSafe};
use std::sync::Mutex;
use std::time::Instant;

use audit::{AuditRing, XstansCapAuditEntry};
use policy::PolicyConfig;

pub const XSTANS_CAP_ABI_VERSION: u32 = 3;

const CAP_NAMES_CSTR: [&[u8]; 9] = [
    b"\0",
    b"window.manage\0",
    b"display.introspect\0",
    b"display.capture\0",
    b"input.hotkey\0",
    b"input.inject\0",
    b"selection.bridge\0",
    b"display.configure\0",
    b"session.lock\0",
];

pub fn cap_name_to_id(name: &str) -> u32 {
    match name {
        "window.manage" => 1,
        "display.introspect" => 2,
        "display.capture" => 3,
        "input.hotkey" => 4,
        "input.inject" => 5,
        "selection.bridge" => 6,
        "display.configure" => 7,
        "session.lock" => 8,
        _ => 0,
    }
}

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub enum XstansCapMode {
    Disabled = 0,
    Permissive = 1,
    Enforce = 2,
}

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub enum XstansCapVerdict {
    Deny = 0,
    Allow = 1,
    Ask = 2,
}

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub enum XstansCapReason {
    DefaultDeny = 0,
    ActiveGrant = 1,
    PolicyRule = 2,
    Permissive = 3,
    Delegate = 4,
    InvalidReq = 5,
}

#[repr(C)]
pub struct XstansCapRequest {
    pub client_uid: u32,
    pub client_pid: u32,
    pub cgroup_path: *const c_char,
    pub exe_path: *const c_char,
    pub capability: *const c_char,
    pub target_object_id: u64,
}

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub struct XstansCapGrantInfo {
    pub client_pid: u32,
    pub cap_id: u32,
    pub target_object_id: u64,
    pub expires_monotonic_ms: u64,
}

struct BrokerState {
    /// Per-PID active grants: (cap_id, target_object_id) -> expires_monotonic_ms (0 = session).
    grants: HashMap<u32, HashMap<(u32, u64), u64>>,
    policy_path: Option<String>,
    policy: PolicyConfig,
    mode_override: Option<XstansCapMode>,
    audit: AuditRing,
    epoch: Instant,
}

impl BrokerState {
    fn now_ms(&self) -> u64 {
        // Never return 0 so 0 remains unambiguously "session lifetime"
        (self.epoch.elapsed().as_millis() as u64).saturating_add(1)
    }

    fn effective_mode(&self) -> XstansCapMode {
        self.mode_override.unwrap_or(self.policy.mode)
    }

    fn prune_expired(&mut self, pid: u32, now_ms: u64) {
        if let Some(pid_map) = self.grants.get_mut(&pid) {
            pid_map.retain(|_, &mut exp| exp == 0 || exp > now_ms);
            if pid_map.is_empty() {
                self.grants.remove(&pid);
            }
        }
    }

    fn record_audit(
        &mut self,
        client_uid: u32,
        client_pid: u32,
        cap_id: u32,
        target_object_id: u64,
        verdict: XstansCapVerdict,
        reason: XstansCapReason,
    ) {
        let ts = self.now_ms();
        self.audit.push(XstansCapAuditEntry {
            timestamp_ms: ts,
            client_uid,
            client_pid,
            cap_id,
            target_object_id,
            verdict: verdict as u8,
            reason: reason as u8,
            pad0: 0,
        });
    }
}

pub struct XstansCapBroker {
    state: Mutex<BrokerState>,
}

unsafe fn cstr_to_str<'a>(ptr: *const c_char) -> Option<&'a str> {
    if ptr.is_null() {
        return None;
    }
    // SAFETY: caller guarantees ptr is a valid NUL-terminated C string for 'a.
    unsafe { CStr::from_ptr(ptr) }.to_str().ok()
}

impl XstansCapBroker {
    fn new(policy_path: Option<String>) -> Self {
        let policy = match policy_path.as_deref() {
            Some(path) => PolicyConfig::load_file(path),
            None => PolicyConfig::default(),
        };
        Self {
            state: Mutex::new(BrokerState {
                grants: HashMap::new(),
                policy_path,
                policy,
                mode_override: None,
                audit: AuditRing::default(),
                epoch: Instant::now(),
            }),
        }
    }

    fn reload(&self) -> bool {
        let Ok(mut guard) = self.state.lock() else {
            return false;
        };
        let Some(ref path) = guard.policy_path else {
            guard.policy = PolicyConfig::default();
            return true;
        };
        match std::fs::read_to_string(path) {
            Ok(text) => {
                guard.policy = PolicyConfig::parse(&text);
                true
            }
            Err(_) => false,
        }
    }

    fn check(
        &self,
        client_uid: u32,
        client_pid: u32,
        cgroup_path: Option<&str>,
        exe_path: Option<&str>,
        capability: &str,
        target_object_id: u64,
    ) -> XstansCapVerdict {
        let cap_id = cap_name_to_id(capability);
        if client_pid == 0 || cap_id == 0 {
            if let Ok(mut guard) = self.state.lock() {
                guard.record_audit(
                    client_uid,
                    client_pid,
                    cap_id,
                    target_object_id,
                    XstansCapVerdict::Deny,
                    XstansCapReason::InvalidReq,
                );
            }
            return XstansCapVerdict::Deny;
        }

        let Ok(mut guard) = self.state.lock() else {
            return XstansCapVerdict::Deny;
        };
        let now_ms = guard.now_ms();
        guard.prune_expired(client_pid, now_ms);

        // 1. Check active runtime grants (global 0 or exact target_object_id)
        if let Some(pid_grants) = guard.grants.get(&client_pid) {
            if pid_grants.contains_key(&(cap_id, 0))
                || pid_grants.contains_key(&(cap_id, target_object_id))
            {
                guard.record_audit(
                    client_uid,
                    client_pid,
                    cap_id,
                    target_object_id,
                    XstansCapVerdict::Allow,
                    XstansCapReason::ActiveGrant,
                );
                return XstansCapVerdict::Allow;
            }
        }

        // 2. Evaluate policy rules in order
        if let Some(verdict) = guard.policy.evaluate(client_uid, cgroup_path, exe_path, cap_id) {
            guard.record_audit(
                client_uid,
                client_pid,
                cap_id,
                target_object_id,
                verdict,
                XstansCapReason::PolicyRule,
            );
            return verdict;
        }

        // 3. Default deny
        guard.record_audit(
            client_uid,
            client_pid,
            cap_id,
            target_object_id,
            XstansCapVerdict::Deny,
            XstansCapReason::DefaultDeny,
        );
        XstansCapVerdict::Deny
    }

    fn grant_client_ttl(
        &self,
        client_pid: u32,
        capability: &str,
        target_object_id: u64,
        ttl_ms: u64,
    ) -> bool {
        let cap_id = cap_name_to_id(capability);
        if client_pid == 0 || cap_id == 0 {
            return false;
        }
        let Ok(mut guard) = self.state.lock() else {
            return false;
        };
        let expires = if ttl_ms == 0 {
            0
        } else {
            guard.now_ms().saturating_add(ttl_ms)
        };
        guard
            .grants
            .entry(client_pid)
            .or_default()
            .insert((cap_id, target_object_id), expires);
        true
    }

    fn revoke_grant(&self, client_pid: u32, capability: &str, target_object_id: u64) -> bool {
        let cap_id = cap_name_to_id(capability);
        if client_pid == 0 || cap_id == 0 {
            return false;
        }
        let Ok(mut guard) = self.state.lock() else {
            return false;
        };
        let removed = if let Some(pid_map) = guard.grants.get_mut(&client_pid) {
            let r = pid_map.remove(&(cap_id, target_object_id)).is_some();
            if pid_map.is_empty() {
                guard.grants.remove(&client_pid);
            }
            r
        } else {
            false
        };
        removed
    }

    fn revoke_client(&self, client_pid: u32) {
        if client_pid == 0 {
            return;
        }
        if let Ok(mut guard) = self.state.lock() {
            guard.grants.remove(&client_pid);
        }
    }

    fn revoke_object(&self, target_object_id: u64) {
        if target_object_id == 0 {
            return;
        }
        if let Ok(mut guard) = self.state.lock() {
            guard.grants.retain(|_, pid_map| {
                pid_map.retain(|&(_, obj), _| obj != target_object_id);
                !pid_map.is_empty()
            });
        }
    }

    fn list_grants(&self, client_pid: u32, out: &mut [XstansCapGrantInfo]) -> usize {
        if client_pid == 0 {
            return 0;
        }
        let Ok(mut guard) = self.state.lock() else {
            return 0;
        };
        let now_ms = guard.now_ms();
        guard.prune_expired(client_pid, now_ms);

        let Some(pid_map) = guard.grants.get(&client_pid) else {
            return 0;
        };
        let mut items: Vec<XstansCapGrantInfo> = pid_map
            .iter()
            .map(|(&(cap_id, target_object_id), &exp)| XstansCapGrantInfo {
                client_pid,
                cap_id,
                target_object_id,
                expires_monotonic_ms: exp,
            })
            .collect();
        items.sort_by_key(|g| (g.cap_id, g.target_object_id));

        let n = items.len().min(out.len());
        out[..n].copy_from_slice(&items[..n]);
        n
    }
}

#[no_mangle]
pub extern "C" fn xstans_cap_abi_version() -> u32 {
    XSTANS_CAP_ABI_VERSION
}

#[no_mangle]
pub extern "C" fn xstans_cap_id_name(cap_id: u32) -> *const c_char {
    let idx = cap_id as usize;
    if idx >= 1 && idx < CAP_NAMES_CSTR.len() {
        CAP_NAMES_CSTR[idx].as_ptr() as *const c_char
    } else {
        std::ptr::null()
    }
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_name_to_id(name: *const c_char) -> u32 {
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: caller guarantees name is NUL-terminated or null.
        let Some(s) = (unsafe { cstr_to_str(name) }) else {
            return 0;
        };
        cap_name_to_id(s)
    }));
    result.unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_new(
    policy_path: *const c_char,
) -> *mut XstansCapBroker {
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        let path = if policy_path.is_null() {
            None
        } else {
            // SAFETY: policy_path is non-null C string.
            unsafe { cstr_to_str(policy_path) }.map(str::to_owned)
        };
        Box::into_raw(Box::new(XstansCapBroker::new(path)))
    }));
    result.unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_free(broker: *mut XstansCapBroker) {
    if broker.is_null() {
        return;
    }
    let _ = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker was created by xstans_cap_broker_new.
        drop(unsafe { Box::from_raw(broker) });
    }));
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_reload(broker: *mut XstansCapBroker) -> bool {
    if broker.is_null() {
        return false;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        unsafe { &*broker }.reload()
    }));
    result.unwrap_or(false)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_mode(broker: *mut XstansCapBroker) -> XstansCapMode {
    if broker.is_null() {
        return XstansCapMode::Enforce;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        let Ok(guard) = unsafe { &*broker }.state.lock() else {
            return XstansCapMode::Enforce;
        };
        guard.effective_mode()
    }));
    result.unwrap_or(XstansCapMode::Enforce)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_set_mode(
    broker: *mut XstansCapBroker,
    mode: XstansCapMode,
) {
    if broker.is_null() {
        return;
    }
    let _ = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        if let Ok(mut guard) = unsafe { &*broker }.state.lock() {
            guard.mode_override = Some(mode);
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_focused_selection(
    broker: *mut XstansCapBroker,
) -> bool {
    if broker.is_null() {
        return false;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        let Ok(guard) = unsafe { &*broker }.state.lock() else {
            return false;
        };
        guard.policy.focused_selection
    }));
    result.unwrap_or(false)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_ask_timeout_ms(broker: *mut XstansCapBroker) -> u32 {
    if broker.is_null() {
        return policy::DEFAULT_ASK_TIMEOUT_MS;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        let Ok(guard) = unsafe { &*broker }.state.lock() else {
            return policy::DEFAULT_ASK_TIMEOUT_MS;
        };
        guard.policy.ask_timeout_ms
    }));
    result.unwrap_or(policy::DEFAULT_ASK_TIMEOUT_MS)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_can_share_object(
    broker: *mut XstansCapBroker,
    client_uid: u32,
    cgroup_path: *const c_char,
    exe_path: *const c_char,
) -> bool {
    if broker.is_null() {
        return false;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null; optional strings checked for null/UTF-8.
        let cg = if cgroup_path.is_null() {
            None
        } else {
            match unsafe { cstr_to_str(cgroup_path) } {
                Some(s) => Some(s),
                None => return false,
            }
        };
        let exe = if exe_path.is_null() {
            None
        } else {
            match unsafe { cstr_to_str(exe_path) } {
                Some(s) => Some(s),
                None => return false,
            }
        };
        let Ok(guard) = unsafe { &*broker }.state.lock() else {
            return false;
        };
        guard.policy.can_share_object(client_uid, cg, exe)
    }));
    result.unwrap_or(false)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_check(
    broker: *mut XstansCapBroker,
    req: *const XstansCapRequest,
) -> XstansCapVerdict {
    if broker.is_null() || req.is_null() {
        return XstansCapVerdict::Deny;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker and req are non-null.
        let broker_ref = unsafe { &*broker };
        let req_ref = unsafe { &*req };
        let Some(cap) = (unsafe { cstr_to_str(req_ref.capability) }) else {
            return XstansCapVerdict::Deny;
        };
        let cg = if req_ref.cgroup_path.is_null() {
            None
        } else {
            match unsafe { cstr_to_str(req_ref.cgroup_path) } {
                Some(s) => Some(s),
                None => return XstansCapVerdict::Deny,
            }
        };
        let exe = if req_ref.exe_path.is_null() {
            None
        } else {
            match unsafe { cstr_to_str(req_ref.exe_path) } {
                Some(s) => Some(s),
                None => return XstansCapVerdict::Deny,
            }
        };
        broker_ref.check(
            req_ref.client_uid,
            req_ref.client_pid,
            cg,
            exe,
            cap,
            req_ref.target_object_id,
        )
    }));
    result.unwrap_or(XstansCapVerdict::Deny)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_grant_client(
    broker: *mut XstansCapBroker,
    client_pid: u32,
    capability: *const c_char,
    target_object_id: u64,
) -> bool {
    // SAFETY: forwards validated arguments to xstans_cap_grant_client_ttl.
    unsafe { xstans_cap_grant_client_ttl(broker, client_pid, capability, target_object_id, 0) }
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_grant_client_ttl(
    broker: *mut XstansCapBroker,
    client_pid: u32,
    capability: *const c_char,
    target_object_id: u64,
    ttl_ms: u64,
) -> bool {
    if broker.is_null() || capability.is_null() {
        return false;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker and capability are non-null.
        let broker_ref = unsafe { &*broker };
        let Some(cap) = (unsafe { cstr_to_str(capability) }) else {
            return false;
        };
        broker_ref.grant_client_ttl(client_pid, cap, target_object_id, ttl_ms)
    }));
    result.unwrap_or(false)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_revoke_grant(
    broker: *mut XstansCapBroker,
    client_pid: u32,
    capability: *const c_char,
    target_object_id: u64,
) -> bool {
    if broker.is_null() || capability.is_null() {
        return false;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker and capability are non-null.
        let broker_ref = unsafe { &*broker };
        let Some(cap) = (unsafe { cstr_to_str(capability) }) else {
            return false;
        };
        broker_ref.revoke_grant(client_pid, cap, target_object_id)
    }));
    result.unwrap_or(false)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_revoke_client(
    broker: *mut XstansCapBroker,
    client_pid: u32,
) {
    if broker.is_null() {
        return;
    }
    let _ = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        unsafe { &*broker }.revoke_client(client_pid);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_revoke_object(
    broker: *mut XstansCapBroker,
    target_object_id: u64,
) {
    if broker.is_null() {
        return;
    }
    let _ = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        unsafe { &*broker }.revoke_object(target_object_id);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_list_grants(
    broker: *mut XstansCapBroker,
    client_pid: u32,
    out: *mut XstansCapGrantInfo,
    max_entries: usize,
) -> usize {
    if broker.is_null() || out.is_null() || max_entries == 0 {
        return 0;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: out points to at least max_entries writable elements.
        let slice = unsafe { std::slice::from_raw_parts_mut(out, max_entries) };
        unsafe { &*broker }.list_grants(client_pid, slice)
    }));
    result.unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_audit_record(
    broker: *mut XstansCapBroker,
    client_uid: u32,
    client_pid: u32,
    cap_id: u32,
    target_object_id: u64,
    verdict: XstansCapVerdict,
    reason: XstansCapReason,
) {
    if broker.is_null() {
        return;
    }
    let _ = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker is non-null.
        if let Ok(mut guard) = unsafe { &*broker }.state.lock() {
            guard.record_audit(
                client_uid,
                client_pid,
                cap_id,
                target_object_id,
                verdict,
                reason,
            );
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_audit_read(
    broker: *mut XstansCapBroker,
    out: *mut XstansCapAuditEntry,
    max_entries: usize,
) -> usize {
    if broker.is_null() || out.is_null() || max_entries == 0 {
        return 0;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: out points to at least max_entries writable elements.
        let slice = unsafe { std::slice::from_raw_parts_mut(out, max_entries) };
        let Ok(guard) = unsafe { &*broker }.state.lock() else {
            return 0;
        };
        guard.audit.copy_out(slice)
    }));
    result.unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn abi_version_and_cap_names() {
        assert_eq!(xstans_cap_abi_version(), 3);
        for id in 1..=8u32 {
            let ptr = xstans_cap_id_name(id);
            assert!(!ptr.is_null());
            let back = unsafe { xstans_cap_name_to_id(ptr) };
            assert_eq!(back, id);
        }
        assert!(xstans_cap_id_name(0).is_null());
        assert!(xstans_cap_id_name(9).is_null());
        assert!(xstans_cap_id_name(99).is_null());
    }

    #[test]
    fn default_deny_and_null_safety() {
        unsafe {
            assert_eq!(
                xstans_cap_check(std::ptr::null_mut(), std::ptr::null()),
                XstansCapVerdict::Deny
            );
            let broker = xstans_cap_broker_new(std::ptr::null());
            assert!(!broker.is_null());
            assert_eq!(xstans_cap_broker_mode(broker), XstansCapMode::Enforce);
            assert!(xstans_cap_broker_focused_selection(broker));
            assert_eq!(xstans_cap_broker_ask_timeout_ms(broker), 5000);

            let cap = CString::new("display.capture").unwrap();
            let req = XstansCapRequest {
                client_uid: 1000,
                client_pid: 1234,
                cgroup_path: std::ptr::null(),
                exe_path: std::ptr::null(),
                capability: cap.as_ptr(),
                target_object_id: 42,
            };
            assert_eq!(xstans_cap_check(broker, &req), XstansCapVerdict::Deny);
            xstans_cap_broker_free(broker);
        }
    }

    #[test]
    fn policy_rules_matching_and_share_object() {
        let conf = r#"
# Test policy
[defaults]
mode = permissive
focused_selection = false
ask_timeout_ms = 2500
allow_share_object = true

[[rule]]
exe_basename = ocimum-wm
capability = window.manage
verdict = allow

[[rule]]
cgroup_prefix = /system.slice/starah-
capability = *
verdict = ask
allow_share_object = false

[[rule]]
uid = 1000
capability = display.capture
verdict = ask
"#;
        let cfg = PolicyConfig::parse(conf);
        assert_eq!(cfg.mode, XstansCapMode::Permissive);
        assert!(!cfg.focused_selection);
        assert_eq!(cfg.ask_timeout_ms, 2500);

        assert_eq!(
            cfg.evaluate(1000, None, Some("/nix/store/abc-ocimum/bin/ocimum-wm"), 1),
            Some(XstansCapVerdict::Allow)
        );
        assert_eq!(
            cfg.evaluate(1000, Some("/system.slice/starah-assistant.service"), None, 5),
            Some(XstansCapVerdict::Ask)
        );
        assert!(!cfg.can_share_object(1000, Some("/system.slice/starah-assistant.service"), None));
        assert!(cfg.can_share_object(1000, Some("/user.slice/app.scope"), None));
        assert_eq!(
            cfg.evaluate(1000, Some("/user.slice/app.scope"), None, 3),
            Some(XstansCapVerdict::Ask)
        );
        assert_eq!(
            cfg.evaluate(2000, Some("/user.slice/app.scope"), None, 3),
            None
        );
    }

    #[test]
    fn ttl_object_revoke_list_and_audit() {
        let broker = XstansCapBroker::new(None);
        assert!(broker.grant_client_ttl(100, "display.capture", 0x55, 0));
        assert!(broker.grant_client_ttl(200, "display.capture", 0x55, 0));
        assert!(broker.grant_client_ttl(200, "input.hotkey", 0, 0));

        let mut list = [XstansCapGrantInfo {
            client_pid: 0,
            cap_id: 0,
            target_object_id: 0,
            expires_monotonic_ms: 0,
        }; 8];
        let n = broker.list_grants(200, &mut list);
        assert_eq!(n, 2);

        // Revoking object 0x55 removes it from BOTH PID 100 and PID 200, keeping global 0 intact
        broker.revoke_object(0x55);
        assert_eq!(broker.check(1000, 100, None, None, "display.capture", 0x55), XstansCapVerdict::Deny);
        assert_eq!(broker.check(1000, 200, None, None, "display.capture", 0x55), XstansCapVerdict::Deny);
        assert_eq!(broker.check(1000, 200, None, None, "input.hotkey", 0x99), XstansCapVerdict::Allow);

        // Fine-grained revoke_grant
        assert!(broker.revoke_grant(200, "input.hotkey", 0));
        assert!(!broker.revoke_grant(200, "input.hotkey", 0));
        assert_eq!(broker.check(1000, 200, None, None, "input.hotkey", 0), XstansCapVerdict::Deny);

        // Audit ring captured all decisions
        let guard = broker.state.lock().unwrap();
        assert!(guard.audit.len() >= 4);
    }
}
