// SPDX-License-Identifier: MIT
//
// xstans-cap: Default-isolated, opt-in inter-app display capability broker.
// Zero external crate dependencies (std-only) for deterministic offline Nix builds.

#![deny(unsafe_op_in_unsafe_fn)]

use std::collections::{HashMap, HashSet};
use std::ffi::{c_char, CStr};
use std::panic::{self, AssertUnwindSafe};
use std::sync::Mutex;

pub const XSTANS_CAP_ABI_VERSION: u32 = 1;

const KNOWN_CAPABILITIES: &[&str] = &[
    "window.manage",
    "display.introspect",
    "display.capture",
    "input.hotkey",
    "input.inject",
    "selection.bridge",
];

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq, Eq)]
pub enum XstansCapVerdict {
    Deny = 0,
    Allow = 1,
    Ask = 2,
}

#[repr(C)]
pub struct XstansCapRequest {
    pub client_uid: u32,
    pub client_pid: u32,
    pub cgroup_path: *const c_char,
    pub capability: *const c_char,
    pub target_object_id: u64,
}

#[derive(Default)]
struct BrokerState {
    /// Per-PID set of granted (capability, target_object_id) tuples.
    /// target_object_id == 0 grants global scope for that capability.
    grants: HashMap<u32, HashSet<(String, u64)>>,
    _policy_path: Option<String>,
}

pub struct XstansCapBroker {
    state: Mutex<BrokerState>,
}

fn is_known_capability(cap: &str) -> bool {
    KNOWN_CAPABILITIES.contains(&cap)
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
        Self {
            state: Mutex::new(BrokerState {
                grants: HashMap::new(),
                _policy_path: policy_path,
            }),
        }
    }

    fn check(&self, client_pid: u32, capability: &str, target_object_id: u64) -> XstansCapVerdict {
        if client_pid == 0 || !is_known_capability(capability) {
            return XstansCapVerdict::Deny;
        }
        let Ok(guard) = self.state.lock() else {
            // Fail closed on lock poison
            return XstansCapVerdict::Deny;
        };
        let Some(pid_grants) = guard.grants.get(&client_pid) else {
            return XstansCapVerdict::Deny;
        };
        let cap_owned = capability.to_owned();
        if pid_grants.contains(&(cap_owned.clone(), 0))
            || pid_grants.contains(&(cap_owned, target_object_id))
        {
            XstansCapVerdict::Allow
        } else {
            XstansCapVerdict::Deny
        }
    }

    fn grant_client(&self, client_pid: u32, capability: &str, target_object_id: u64) -> bool {
        if client_pid == 0 || !is_known_capability(capability) {
            return false;
        }
        let Ok(mut guard) = self.state.lock() else {
            return false;
        };
        guard
            .grants
            .entry(client_pid)
            .or_default()
            .insert((capability.to_owned(), target_object_id));
        true
    }

    fn revoke_client(&self, client_pid: u32) {
        if client_pid == 0 {
            return;
        }
        if let Ok(mut guard) = self.state.lock() {
            guard.grants.remove(&client_pid);
        }
    }
}

#[no_mangle]
pub extern "C" fn xstans_cap_abi_version() -> u32 {
    XSTANS_CAP_ABI_VERSION
}

#[no_mangle]
pub unsafe extern "C" fn xstans_cap_broker_new(
    policy_path: *const c_char,
) -> *mut XstansCapBroker {
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        let path = if policy_path.is_null() {
            None
        } else {
            // SAFETY: policy_path is non-null and expected to be a valid C string.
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
        // SAFETY: broker was allocated by xstans_cap_broker_new via Box::into_raw.
        drop(unsafe { Box::from_raw(broker) });
    }));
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
        // SAFETY: broker and req are non-null pointers from the C caller.
        let broker_ref = unsafe { &*broker };
        let req_ref = unsafe { &*req };
        let Some(cap) = (unsafe { cstr_to_str(req_ref.capability) }) else {
            return XstansCapVerdict::Deny;
        };
        // Validate optional cgroup_path UTF-8 if provided (fail closed on garbage).
        if !req_ref.cgroup_path.is_null() && unsafe { cstr_to_str(req_ref.cgroup_path) }.is_none() {
            return XstansCapVerdict::Deny;
        }
        broker_ref.check(req_ref.client_pid, cap, req_ref.target_object_id)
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
    if broker.is_null() || capability.is_null() {
        return false;
    }
    let result = panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: broker and capability are non-null pointers from the C caller.
        let broker_ref = unsafe { &*broker };
        let Some(cap) = (unsafe { cstr_to_str(capability) }) else {
            return false;
        };
        broker_ref.grant_client(client_pid, cap, target_object_id)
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
        let broker_ref = unsafe { &*broker };
        broker_ref.revoke_client(client_pid);
    }));
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;

    #[test]
    fn abi_version_matches() {
        assert_eq!(xstans_cap_abi_version(), 1);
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
            assert_eq!(
                xstans_cap_check(broker, std::ptr::null()),
                XstansCapVerdict::Deny
            );

            let cap = CString::new("display.capture").unwrap();
            let req = XstansCapRequest {
                client_uid: 1000,
                client_pid: 1234,
                cgroup_path: std::ptr::null(),
                capability: cap.as_ptr(),
                target_object_id: 42,
            };
            assert_eq!(xstans_cap_check(broker, &req), XstansCapVerdict::Deny);
            xstans_cap_broker_free(broker);
        }
    }

    #[test]
    fn scoped_grant_wildcard_and_revoke() {
        unsafe {
            let broker = xstans_cap_broker_new(std::ptr::null());
            let cap_capture = CString::new("display.capture").unwrap();
            let cap_hotkey = CString::new("input.hotkey").unwrap();
            let cap_unknown = CString::new("unknown.priv").unwrap();
            let cgroup = CString::new("/user.slice/user-1000.slice/app.scope").unwrap();

            // Unknown capability is rejected on grant
            assert!(!xstans_cap_grant_client(broker, 100, cap_unknown.as_ptr(), 0));

            // Scoped grant for PID 100 on window 0x42
            assert!(xstans_cap_grant_client(broker, 100, cap_capture.as_ptr(), 0x42));
            let req_ok = XstansCapRequest {
                client_uid: 1000,
                client_pid: 100,
                cgroup_path: cgroup.as_ptr(),
                capability: cap_capture.as_ptr(),
                target_object_id: 0x42,
            };
            let req_wrong_target = XstansCapRequest {
                target_object_id: 0x99,
                ..req_ok
            };
            let req_other_pid = XstansCapRequest {
                client_pid: 200,
                ..req_ok
            };
            assert_eq!(xstans_cap_check(broker, &req_ok), XstansCapVerdict::Allow);
            assert_eq!(xstans_cap_check(broker, &req_wrong_target), XstansCapVerdict::Deny);
            assert_eq!(xstans_cap_check(broker, &req_other_pid), XstansCapVerdict::Deny);

            // Global grant (target_object_id = 0) on input.hotkey for PID 200
            assert!(xstans_cap_grant_client(broker, 200, cap_hotkey.as_ptr(), 0));
            let req_global = XstansCapRequest {
                client_uid: 1000,
                client_pid: 200,
                cgroup_path: cgroup.as_ptr(),
                capability: cap_hotkey.as_ptr(),
                target_object_id: 999,
            };
            assert_eq!(xstans_cap_check(broker, &req_global), XstansCapVerdict::Allow);

            // Revoke PID 100 immediately; PID 200 unaffected
            xstans_cap_revoke_client(broker, 100);
            assert_eq!(xstans_cap_check(broker, &req_ok), XstansCapVerdict::Deny);
            assert_eq!(xstans_cap_check(broker, &req_global), XstansCapVerdict::Allow);

            xstans_cap_broker_free(broker);
        }
    }
}
