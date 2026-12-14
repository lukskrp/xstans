// SPDX-License-Identifier: MIT
//
// Zero-dependency INI/TOML-subset policy parser and rule evaluator for xstans-cap.

use crate::{cap_name_to_id, XstansCapMode, XstansCapVerdict};

pub const DEFAULT_ASK_TIMEOUT_MS: u32 = 5000;
const MIN_ASK_TIMEOUT_MS: u32 = 100;
const MAX_ASK_TIMEOUT_MS: u32 = 60_000;

#[derive(Debug, Clone)]
pub struct PolicyRule {
    pub uid: Option<u32>,
    pub cgroup_prefix: Option<String>,
    pub exe_path: Option<String>,
    pub exe_basename: Option<String>,
    /// None means wildcard "*".
    pub capability_id: Option<u32>,
    pub verdict: Option<XstansCapVerdict>,
    pub allow_share_object: Option<bool>,
}

impl Default for PolicyRule {
    fn default() -> Self {
        Self {
            uid: None,
            cgroup_prefix: None,
            exe_path: None,
            exe_basename: None,
            capability_id: None,
            verdict: None,
            allow_share_object: None,
        }
    }
}

#[derive(Debug, Clone)]
pub struct PolicyConfig {
    pub mode: XstansCapMode,
    pub focused_selection: bool,
    pub ask_timeout_ms: u32,
    pub allow_share_object: bool,
    pub rules: Vec<PolicyRule>,
}

impl Default for PolicyConfig {
    fn default() -> Self {
        Self {
            mode: XstansCapMode::Enforce,
            focused_selection: true,
            ask_timeout_ms: DEFAULT_ASK_TIMEOUT_MS,
            allow_share_object: true,
            rules: Vec::new(),
        }
    }
}

fn unquote(val: &str) -> &str {
    let trimmed = val.trim();
    if trimmed.len() >= 2
        && ((trimmed.starts_with('"') && trimmed.ends_with('"'))
            || (trimmed.starts_with('\'') && trimmed.ends_with('\'')))
    {
        &trimmed[1..trimmed.len() - 1]
    } else {
        trimmed
    }
}

fn parse_bool(val: &str) -> Option<bool> {
    match val.to_ascii_lowercase().as_str() {
        "true" | "1" | "yes" | "on" => Some(true),
        "false" | "0" | "no" | "off" => Some(false),
        _ => None,
    }
}

fn parse_mode(val: &str) -> Option<XstansCapMode> {
    match val.to_ascii_lowercase().as_str() {
        "disabled" | "off" => Some(XstansCapMode::Disabled),
        "permissive" | "audit" => Some(XstansCapMode::Permissive),
        "enforce" | "strict" => Some(XstansCapMode::Enforce),
        _ => None,
    }
}

fn parse_verdict(val: &str) -> Option<XstansCapVerdict> {
    match val.to_ascii_lowercase().as_str() {
        "deny" => Some(XstansCapVerdict::Deny),
        "allow" => Some(XstansCapVerdict::Allow),
        "ask" => Some(XstansCapVerdict::Ask),
        _ => None,
    }
}

fn exe_basename(path: &str) -> &str {
    match path.rsplit_once('/') {
        Some((_, base)) => base,
        None => path,
    }
}

impl PolicyRule {
    fn matches_principal(
        &self,
        client_uid: u32,
        cgroup_path: Option<&str>,
        exe_path: Option<&str>,
    ) -> bool {
        if let Some(uid) = self.uid {
            if uid != client_uid {
                return false;
            }
        }
        if let Some(ref prefix) = self.cgroup_prefix {
            match cgroup_path {
                Some(cg) if cg.starts_with(prefix.as_str()) => {}
                _ => return false,
            }
        }
        if let Some(ref expected_exe) = self.exe_path {
            match exe_path {
                Some(exe) if exe == expected_exe.as_str() => {}
                _ => return false,
            }
        }
        if let Some(ref expected_base) = self.exe_basename {
            match exe_path {
                Some(exe) if exe_basename(exe) == expected_base.as_str() => {}
                _ => return false,
            }
        }
        true
    }
}

impl PolicyConfig {
    pub fn parse(text: &str) -> Self {
        let mut cfg = Self::default();
        enum Section {
            None,
            Defaults,
            Rule,
        }
        let mut section = Section::None;
        let mut current_rule: Option<PolicyRule> = None;

        for raw_line in text.lines() {
            // Strip leading/trailing whitespace and full-line comments
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                continue;
            }

            if line == "[defaults]" {
                if let Some(r) = current_rule.take() {
                    cfg.rules.push(r);
                }
                section = Section::Defaults;
                continue;
            }
            if line == "[[rule]]" || line == "[rule]" {
                if let Some(r) = current_rule.take() {
                    cfg.rules.push(r);
                }
                current_rule = Some(PolicyRule::default());
                section = Section::Rule;
                continue;
            }

            let Some((raw_k, raw_v)) = line.split_once('=') else {
                continue;
            };
            let key = raw_k.trim().to_ascii_lowercase();
            // Strip trailing inline comment starting with " #" or " ;"
            let v_no_comment = raw_v
                .split(" #")
                .next()
                .unwrap_or(raw_v)
                .split(" ;")
                .next()
                .unwrap_or(raw_v);
            let val = unquote(v_no_comment);

            match section {
                Section::Defaults => match key.as_str() {
                    "mode" => {
                        if let Some(m) = parse_mode(val) {
                            cfg.mode = m;
                        }
                    }
                    "focused_selection" => {
                        if let Some(b) = parse_bool(val) {
                            cfg.focused_selection = b;
                        }
                    }
                    "ask_timeout_ms" => {
                        if let Ok(ms) = val.parse::<u32>() {
                            cfg.ask_timeout_ms = ms.clamp(MIN_ASK_TIMEOUT_MS, MAX_ASK_TIMEOUT_MS);
                        }
                    }
                    "allow_share_object" => {
                        if let Some(b) = parse_bool(val) {
                            cfg.allow_share_object = b;
                        }
                    }
                    _ => {}
                },
                Section::Rule => {
                    if let Some(ref mut rule) = current_rule {
                        match key.as_str() {
                            "uid" => {
                                if val == "*" {
                                    rule.uid = None;
                                } else if let Ok(u) = val.parse::<u32>() {
                                    rule.uid = Some(u);
                                }
                            }
                            "cgroup_prefix" => {
                                if !val.is_empty() && val != "*" {
                                    rule.cgroup_prefix = Some(val.to_owned());
                                }
                            }
                            "exe_path" => {
                                if !val.is_empty() && val != "*" {
                                    rule.exe_path = Some(val.to_owned());
                                }
                            }
                            "exe_basename" => {
                                if !val.is_empty() && val != "*" {
                                    rule.exe_basename = Some(val.to_owned());
                                }
                            }
                            "capability" => {
                                if val == "*" {
                                    rule.capability_id = None;
                                } else {
                                    let id = cap_name_to_id(val);
                                    if id != 0 {
                                        rule.capability_id = Some(id);
                                    } else {
                                        // Invalid capability name never matches anything
                                        rule.capability_id = Some(u32::MAX);
                                    }
                                }
                            }
                            "verdict" => {
                                rule.verdict = parse_verdict(val);
                            }
                            "allow_share_object" => {
                                rule.allow_share_object = parse_bool(val);
                            }
                            _ => {}
                        }
                    }
                }
                Section::None => {}
            }
        }

        if let Some(r) = current_rule.take() {
            cfg.rules.push(r);
        }
        cfg
    }

    pub fn load_file(path: &str) -> Self {
        match std::fs::read_to_string(path) {
            Ok(text) => Self::parse(&text),
            Err(_) => Self::default(),
        }
    }

    pub fn evaluate(
        &self,
        client_uid: u32,
        cgroup_path: Option<&str>,
        exe_path: Option<&str>,
        cap_id: u32,
    ) -> Option<XstansCapVerdict> {
        for rule in &self.rules {
            let Some(verdict) = rule.verdict else {
                continue;
            };
            if let Some(rule_cap) = rule.capability_id {
                if rule_cap != cap_id {
                    continue;
                }
            }
            if rule.matches_principal(client_uid, cgroup_path, exe_path) {
                return Some(verdict);
            }
        }
        None
    }

    pub fn can_share_object(
        &self,
        client_uid: u32,
        cgroup_path: Option<&str>,
        exe_path: Option<&str>,
    ) -> bool {
        for rule in &self.rules {
            let Some(allow_share) = rule.allow_share_object else {
                continue;
            };
            if rule.matches_principal(client_uid, cgroup_path, exe_path) {
                return allow_share;
            }
        }
        self.allow_share_object
    }
}
