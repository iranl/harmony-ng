#!/usr/bin/env node
// Checks the app's contracts against a real Hub, read-only: every GET the app sends, the
// WebSocket snapshot and five seconds of events, each against the app's type and its test fixture
// (src/test/contract). Prints a report; fails when the app could not read an answer as it is.
//
// Usage: HNG_CONTRACT_HUB=<host:port> [HNG_CONTRACT_TOKEN=<token>] npm run contract:hub
import { spawnSync } from 'node:child_process';

if (!process.env.HNG_CONTRACT_HUB) {
  console.error('Set HNG_CONTRACT_HUB to the Hub to check, for example 192.168.1.20:8089.');
  process.exit(2);
}

const run = spawnSync(
  'npx',
  ['vitest', 'run', 'src/test/contract/hub.test.ts', '--disable-console-intercept'],
  { stdio: 'inherit', shell: process.platform === 'win32' },
);
process.exit(run.status ?? 1);
