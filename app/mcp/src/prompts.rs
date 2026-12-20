//! Guided MCP Prompts for day-to-day control, diagnostics, and activity authoring.
use rmcp::{
    model::{
        GetPromptRequestParams, GetPromptResponse, GetPromptResult, ListPromptsResult, Prompt,
        PromptArgument, PromptMessage, Role,
    },
    ErrorData as McpError,
};

pub fn list_prompts() -> ListPromptsResult {
    let prompts = vec![
        Prompt::new(
            "whats-playing",
            Some("Check every enrolled Hub and summarize what is active, sleep timers, and low remote batteries."),
            Some(vec![PromptArgument::new("hub")
                .with_description("Optional Hub alias; omit to inspect all enrolled Hubs.")
                .with_required(false)]),
        )
        .with_title("What's playing?"),
        Prompt::new(
            "diagnose-hub",
            Some("Run a thorough read-only health, storage, service, remote, and log check on one Hub."),
            Some(vec![PromptArgument::new("hub")
                .with_description("Enrolled Hub alias from harmony_hubs.")
                .with_required(true)]),
        )
        .with_title("Diagnose Hub"),
        Prompt::new(
            "troubleshoot-activity",
            Some("Inspect why an activity failed to switch or devices are out of sync, and suggest safe fixes."),
            Some(vec![
                PromptArgument::new("hub")
                    .with_description("Enrolled Hub alias.")
                    .with_required(true),
                PromptArgument::new("activity")
                    .with_description("Optional activity ID or name to inspect.")
                    .with_required(false),
            ]),
        )
        .with_title("Troubleshoot activity"),
        Prompt::new(
            "review-button-map",
            Some("Audit a paired remote's button, layer, screen button, and favorite layout."),
            Some(vec![
                PromptArgument::new("hub")
                    .with_description("Enrolled Hub alias.")
                    .with_required(true),
                PromptArgument::new("slot")
                    .with_description("Optional remote slot number (1..6, default 1).")
                    .with_required(false),
            ]),
        )
        .with_title("Review remote button map"),
        Prompt::new(
            "plan-activity",
            Some("Design a new or updated Harmony-NG activity and preview changes with dry_run before applying."),
            Some(vec![
                PromptArgument::new("hub")
                    .with_description("Enrolled Hub alias.")
                    .with_required(true),
                PromptArgument::new("goal")
                    .with_description("What the activity should do (for example: Watch Apple TV with Denon audio).")
                    .with_required(true),
            ]),
        )
        .with_title("Plan an activity"),
        Prompt::new(
            "daily-control-guide",
            Some("Summarize the control permissions granted to this session and how to operate the Hub safely."),
            Some(vec![PromptArgument::new("hub")
                .with_description("Optional Hub alias.")
                .with_required(false)]),
        )
        .with_title("Daily control guide"),
    ];
    ListPromptsResult::with_all_items(prompts)
}

fn arg<'a>(req: &'a GetPromptRequestParams, key: &str) -> Option<&'a str> {
    req.arguments
        .as_ref()
        .and_then(|m| m.get(key))
        .and_then(|v| v.as_str())
        .map(str::trim)
        .filter(|s| !s.is_empty())
}

fn need<'a>(req: &'a GetPromptRequestParams, key: &str) -> Result<&'a str, McpError> {
    arg(req, key).ok_or_else(|| {
        McpError::invalid_params(
            format!("Prompt '{}' requires argument '{key}'", req.name),
            None,
        )
    })
}

pub fn get_prompt(req: &GetPromptRequestParams) -> Result<GetPromptResponse, McpError> {
    let (description, text) = match req.name.as_str() {
        "whats-playing" => {
            let scope = match arg(req, "hub") {
                Some(h) => format!(
                    "Call `harmony_status`, `harmony_activities`, and `harmony_remotes` for Hub \"{h}\"."
                ),
                None => "Call `harmony_overview` to inspect every enrolled Hub at once.".to_string(),
            };
            (
                "Current room status and battery warnings",
                format!(
                    "{scope} Report concisely:\n\
                     1. Each Hub's current activity (or Off) and whether a switch/update is running.\n\
                     2. Any active sleep timer and remaining minutes.\n\
                     3. Any paired remote with battery below 25% or `in_sync: false`.\n\
                     4. Any unreachable Hubs with their error code."
                ),
            )
        }
        "diagnose-hub" => {
            let hub = need(req, "hub")?;
            (
                "Read-only Hub diagnostic checklist",
                format!(
                    "Run a read-only diagnostic on Harmony-NG Hub \"{hub}\":\n\
                     1. Call `harmony_health`, `harmony_remotes`, and `harmony_plugins` for \"{hub}\".\n\
                     2. Call `harmony_logs` with `source=\"daemon\"` and `max_lines=80` (check `rf` or `btstack` if issues show up).\n\
                     3. Summarize memory headroom (`mem_available_kb`, swap), flash free space (`free_kb` and `cache_free_kb`), service state (RF/BT/MQTT), remote battery/sync/RF link quality, plugin restarts, and any pending firmware updates.\n\
                     4. Never make mutating changes unless the user explicitly asks."
                ),
            )
        }
        "troubleshoot-activity" => {
            let hub = need(req, "hub")?;
            let act = arg(req, "activity").unwrap_or("the currently running activity");
            (
                "Troubleshoot activity switching or out-of-sync devices",
                format!(
                    "Troubleshoot {act} on Hub \"{hub}\":\n\
                     1. Read `harmony_status` and `harmony_activities` for \"{hub}\".\n\
                     2. Call `harmony_activity_details` for the relevant activity ID to inspect `start_sequence`, `stop_sequence`, `device_ids`, and `active_keys`.\n\
                     3. Check `harmony_devices` and `harmony_device_commands` for participating devices to confirm commands and inputs exist.\n\
                     4. Read `harmony_logs` (`source=\"daemon\"`, `max_lines=80`) for recent switch errors.\n\
                     5. If `harmony_activity_help` is available and the user approves, preview with `dry_run: true` first before running it."
                ),
            )
        }
        "review-button-map" => {
            let hub = need(req, "hub")?;
            let slot = arg(req, "slot").unwrap_or("1");
            (
                "Audit remote button, layer, and screen button layout",
                format!(
                    "Review remote slot {slot} on Hub \"{hub}\":\n\
                     1. Call `harmony_remotes`, `harmony_activities`, and `harmony_remote_mapping` (`slot={slot}`) for \"{hub}\".\n\
                     2. Flag missing essential bindings (VolumeUp/Down/Mute, directional pad, Select/Back/Home), duplicate or stale device references, missing `\"-1\"` fallback activity keys, and opportunities to use key layers or favorites.\n\
                     3. If `harmony_save_remote_mapping` is available, propose exact edits and preview with `dry_run: true` before saving."
                ),
            )
        }
        "plan-activity" => {
            let hub = need(req, "hub")?;
            let goal = need(req, "goal")?;
            (
                "Plan and preview a Harmony-NG activity",
                format!(
                    "Plan a Harmony-NG activity on Hub \"{hub}\" for goal: \"{goal}\".\n\
                     1. Read `harmony_devices` and `harmony_activities` for \"{hub}\".\n\
                     2. For each relevant device, call `harmony_device_commands` to verify exact command names, inputs, and holds (never invent command names).\n\
                     3. Propose clean `startSequence` and `stopSequence` steps with sensible power-on delays.\n\
                     4. If `harmony_save_activity` is enabled, call it with `dry_run: true` first and ask the user for confirmation before applying."
                ),
            )
        }
        "daily-control-guide" => {
            let target = arg(req, "hub")
                .map(|h| format!("focusing on Hub \"{h}\""))
                .unwrap_or_else(|| "across all enrolled Hubs".to_string());
            (
                "Summarize granted MCP controls and safe usage",
                format!(
                    "Call `harmony_hubs` and explain what actions are currently permitted {target}.\n\
                     Note which Tier 2 (control) and Tier 3 (admin) capabilities are enabled, and remind the user that mutating tools support `dry_run: true` previews and never ask for passwords, tokens, or pairing codes."
                ),
            )
        }
        _ => {
            return Err(McpError::invalid_params(
                format!("Unknown prompt: {}", req.name),
                None,
            ))
        }
    };
    Ok(
        GetPromptResult::new(vec![PromptMessage::new_text(Role::User, text)])
            .with_description(description)
            .into(),
    )
}
