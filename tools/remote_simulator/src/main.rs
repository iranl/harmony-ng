//! Only the private simulator protocol crosses the child pipes.
use rmcp::{model::*, service::RequestContext, ErrorData, RoleServer, ServerHandler, ServiceExt};
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Write},
    process::{Child, ChildStdout, Command, Stdio},
    sync::Mutex,
};

struct Pipe {
    child: Child,
    output: BufReader<ChildStdout>,
}
impl Pipe {
    fn exchange(&mut self, message: Value) -> std::io::Result<Value> {
        writeln!(self.child.stdin.as_mut().unwrap(), "{message}")?;
        let mut line = String::new();
        self.output.read_line(&mut line)?;
        Ok(serde_json::from_str(&line)?)
    }
}
impl Drop for Pipe {
    fn drop(&mut self) {
        drop(self.child.stdin.take());
        let _ = self.child.wait();
    }
}
struct Simulator {
    pipe: Mutex<Pipe>,
    tools: Vec<Tool>,
}
impl ServerHandler for Simulator {
    fn get_info(&self) -> ServerConfig {
        ServerConfig::new(ServerCapabilities::builder().enable_tools().build())
            .with_server_info(Implementation::new("hng-sim-mcp",env!("CARGO_PKG_VERSION")))
            .with_instructions("Synthetic homes only. Inspect hng_sim_catalog and hng_sim_sessions first. Coordinates are native LCD pixels. Manual clocks only move on input delays and advance.")
    }
    async fn list_tools(
        &self,
        _: Option<PaginatedRequestParams>,
        _: RequestContext<RoleServer>,
    ) -> Result<ListToolsResult, ErrorData> {
        Ok(ListToolsResult::with_all_items(self.tools.clone()))
    }
    async fn call_tool(
        &self,
        req: CallToolRequestParams,
        _: RequestContext<RoleServer>,
    ) -> Result<CallToolResponse, ErrorData> {
        if !self.tools.iter().any(|t| t.name == req.name) {
            return Err(ErrorData::invalid_params("Unknown simulator tool", None));
        }
        let mut v = self
            .pipe
            .lock()
            .unwrap()
            .exchange(json!({"op":req.name,"args":req.arguments.unwrap_or_default()}))
            .map_err(|_| ErrorData::internal_error("Simulator disconnected", None))?;
        if v["error"] == "invalid_arguments" {
            return Err(ErrorData::invalid_params(
                "Invalid simulator arguments",
                Some(v),
            ));
        }
        let image = v.as_object_mut().and_then(|o| o.remove("png"));
        let mut result = if v.get("error").is_some() {
            CallToolResult::structured_error(v)
        } else {
            CallToolResult::structured(v)
        };
        if let Some(Value::String(data)) = image {
            result.content.push(ContentBlock::image(data, "image/png"))
        }
        Ok(result.into())
    }
}
#[tokio::main(flavor = "current_thread")]
async fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut child = Command::new("node")
        .arg(concat!(env!("CARGO_MANIFEST_DIR"), "/server.mjs"))
        .arg("--worker")
        .args(std::env::args().skip(1))
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;
    let mut pipe = Pipe {
        output: BufReader::new(child.stdout.take().unwrap()),
        child,
    };
    let tools = serde_json::from_value(pipe.exchange(json!({"op":"schema"}))?)?;
    Simulator {
        pipe: Mutex::new(pipe),
        tools,
    }
    .serve(rmcp::transport::stdio())
    .await?
    .waiting()
    .await?;
    Ok(())
}
