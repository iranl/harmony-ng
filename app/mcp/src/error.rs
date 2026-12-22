//! Errors a tool returns to the agent: a stable code it can branch on, a
//! message written for the person, and whether trying again can help.
//!
//! Nothing from the Hub's answer body, the network stack or the environment
//! goes into a message: an error never carries an address it was not given,
//! a token or a raw response.
use serde_json::{json, Value};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Code {
    /// The alias is not in the owner's config.
    UnknownHub,
    /// The owner did not grant this control for this Hub.
    NotApproved,
    /// No connection to the Hub (refused, unreachable, reset).
    Unreachable,
    /// The Hub accepted the connection but did not answer in time.
    Timeout,
    /// The Hub needs credentials and none were configured, or they were refused.
    AuthRequired,
    /// The credentials are valid but lack the role this route needs.
    Forbidden,
    /// The configured token variable is missing or malformed.
    TokenMissing,
    /// The Hub at this address reports another unit id.
    IdentityMismatch,
    /// mDNS did not confirm the Hub, so no token was sent.
    IdentityUnconfirmed,
    /// An activity change or a firmware update is running.
    Busy,
    /// The Hub answered something this version does not understand.
    InvalidResponse,
    /// The Hub answered an error status.
    HubError,
    /// A command may or may not have run.
    Uncertain,
    /// Too many requests are in flight in this server.
    Overloaded,
    /// The worker running the request stopped.
    Interrupted,
    /// The activity id is not on the Hub.
    NotFound,
    /// mDNS could not run on this computer.
    DiscoveryUnavailable,
    /// Invalid tool arguments or rejected secret fields.
    InvalidInput,
    /// The Hub refused the operation due to state conflict (HTTP 409).
    Conflict,
}

impl Code {
    pub fn as_str(self) -> &'static str {
        match self {
            Code::UnknownHub => "unknown_hub",
            Code::NotApproved => "not_approved",
            Code::Unreachable => "hub_unreachable",
            Code::Timeout => "hub_timeout",
            Code::AuthRequired => "auth_required",
            Code::Forbidden => "forbidden",
            Code::TokenMissing => "token_missing",
            Code::IdentityMismatch => "identity_mismatch",
            Code::IdentityUnconfirmed => "identity_unconfirmed",
            Code::Busy => "busy",
            Code::InvalidResponse => "invalid_response",
            Code::HubError => "hub_error",
            Code::Uncertain => "outcome_uncertain",
            Code::Overloaded => "overloaded",
            Code::Interrupted => "interrupted",
            Code::NotFound => "not_found",
            Code::DiscoveryUnavailable => "discovery_unavailable",
            Code::InvalidInput => "invalid_input",
            Code::Conflict => "conflict",
        }
    }

    /// Whether the same call can succeed later without the owner changing
    /// anything. Never true for a command whose outcome is unknown.
    pub fn retryable(self) -> bool {
        matches!(
            self,
            Code::Unreachable | Code::Timeout | Code::Busy | Code::Overloaded | Code::HubError
        )
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ToolError {
    pub code: Code,
    pub message: String,
    /// Extra structured fields (no secrets), such as `status` for a Hub error.
    pub detail: Option<Value>,
    /// The same call can succeed later (`Code::retryable`, unless `final_answer`).
    pub retryable: bool,
}

impl ToolError {
    pub fn new(code: Code, message: impl Into<String>) -> Self {
        Self {
            code,
            message: message.into(),
            detail: None,
            retryable: code.retryable(),
        }
    }
    /// For a command the Hub refused: sending the same one again will not help.
    pub fn final_answer(mut self) -> Self {
        self.retryable = false;
        self
    }
    pub fn with_detail(mut self, detail: Value) -> Self {
        self.detail = Some(detail);
        self
    }
    pub fn to_json(&self) -> Value {
        let mut v = json!({"error": {
            "code": self.code.as_str(),
            "message": self.message,
            "retryable": self.retryable,
        }});
        if let Some(d) = &self.detail {
            v["error"]["detail"] = d.clone();
        }
        v
    }
}

impl std::fmt::Display for ToolError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}: {}", self.code.as_str(), self.message)
    }
}

pub type Reply = Result<Value, ToolError>;

pub fn unknown_hub() -> ToolError {
    ToolError::new(
        Code::UnknownHub,
        "Unknown Hub. Use harmony_hubs to list the aliases the owner configured.",
    )
}
