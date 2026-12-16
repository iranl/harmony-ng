import { HubError, HubHttpClient } from '../../lib/services/http';
import { HUB_EVENT_NAMES, type HubEventName } from '../../lib/services/types';
import { HubWsClient } from '../../lib/services/ws';
import { isHubEventName } from '../../lib/services/wsProtocol';
import { webSocketUrlFromBase } from '../../lib/services/wsUrl';
import { isRecord } from '../../lib/util/guards';
import { CONTRACT_ROUTES, EVENT_FIXTURES, SNAPSHOT, eventType } from './routes';
import { compareShapes, shapeOf, type ShapeMismatch } from './shape';
import { checkTypes, type TypedAnswer, type TypeProblem } from './typecheck';

/**
 * The read-only contract check against a real Hub: every GET of `routes.ts` through the app's
 * services, then the WebSocket snapshot and the events of a few seconds through the app's socket
 * client. Each answer is checked against the app's type and compared with its fixture.
 */

export interface ContractTarget {
  /** `http://hub:8089`. */
  baseUrl: string;
  token: string | null;
  /** How long the socket listens for events after the snapshot. */
  listenMs: number;
}

export interface ReadFailure {
  message: string;
  /**
   * The Hub answered with a 4xx other than 401: it refuses this read in its present state (a
   * development build list while authentication is off) or does not have the route yet (an older
   * build).
   */
  refused: boolean;
}

/** What the Hub answered to one read, before any check. */
interface Answer {
  name: string;
  /** What the app's service resolved with, and the type the app gives it. */
  typed?: TypedAnswer;
  /** What the fixture is compared with: the raw answer, or the part the route selects. */
  compared: unknown[];
  fixture?: unknown;
  failure?: ReadFailure;
  /** Problems seen without the compiler: an event type the app's client drops. */
  ignored?: TypeProblem;
}

export interface CheckResult {
  name: string;
  failure?: ReadFailure;
  types: TypeProblem[];
  /** Null when the app's tests have no fixture for this answer, or it could not be read. */
  fixture: ShapeMismatch[] | null;
}

function parseBody(text: string): unknown {
  try {
    return JSON.parse(text) as unknown;
  } catch {
    return text;
  }
}

function readFailure(error: unknown): ReadFailure {
  if (error instanceof HubError && error.status !== null) {
    // A 401 is not a refusal of this read: every read needs the token then.
    const refused = error.kind === 'http' && error.status < 500;
    return { message: `HTTP ${error.status}: ${error.message}`, refused };
  }
  const message = error instanceof Error ? `${error.name}: ${error.message}` : String(error);
  return { message, refused: false };
}

async function readRoutes(target: ContractTarget): Promise<Answer[]> {
  // The routes are read one at a time, so the body last fetched is the raw answer of the
  // route being read: the client and its services stay the app's own.
  let raw: unknown;
  const http = new HubHttpClient({
    baseUrl: target.baseUrl,
    token: target.token,
    fetch: async (input, init) => {
      const response = await globalThis.fetch(input, init);
      raw = parseBody(await response.clone().text());
      return response;
    },
  });
  const answers: Answer[] = [];
  for (const { route, call, type, fixture, select } of CONTRACT_ROUTES) {
    raw = undefined;
    try {
      const value = await call(http);
      answers.push({
        name: route,
        typed: { value, type },
        fixture,
        compared: [select ? select(raw) : raw],
      });
    } catch (error) {
      answers.push({ name: route, compared: [], failure: readFailure(error) });
    }
  }
  return answers;
}

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

/** Frame types that answer the client's own requests rather than report a change. */
const REPLY_TYPES = new Set(['snapshot', 'pong', 'ack']);

async function readSocket(target: ContractTarget): Promise<Answer[]> {
  const unrouted = new Map<string, number>();
  const events = new Map<HubEventName, unknown[]>();
  let snapshot: unknown = null;
  const client = new HubWsClient({
    url: webSocketUrlFromBase(target.baseUrl),
    token: target.token,
    visibility: null,
    online: null,
    onSnapshot: (frame) => (snapshot = frame),
    socketFactory: (url) => {
      const socket = new WebSocket(url);
      // The client drops a frame whose type it does not route (`ha_bridge`): count them here.
      socket.addEventListener('message', ({ data }) => {
        const frame = typeof data === 'string' ? parseBody(data) : null;
        const type = isRecord(frame) ? frame.type : undefined;
        if (typeof type === 'string' && !REPLY_TYPES.has(type) && !isHubEventName(type)) {
          unrouted.set(type, (unrouted.get(type) ?? 0) + 1);
        }
      });
      return socket;
    },
  });
  for (const name of HUB_EVENT_NAMES) {
    client.on(name, (event) => events.set(name, [...(events.get(name) ?? []), event]));
  }
  client.connect();
  await sleep(target.listenMs);
  client.destroy();

  const answers: Answer[] = [
    snapshot === null
      ? { name: 'WS snapshot', compared: [], failure: { message: 'none received', refused: false } }
      : {
          name: 'WS snapshot',
          typed: { value: snapshot, type: SNAPSHOT.type },
          fixture: SNAPSHOT.fixture,
          compared: [snapshot],
        },
  ];
  for (const [name, frames] of events) {
    answers.push({
      name: `WS event ${name} (${frames.length})`,
      typed: { value: frames, type: `${eventType(name)}[]` },
      fixture: EVENT_FIXTURES[name],
      compared: frames,
    });
  }
  for (const [type, count] of unrouted) {
    answers.push({
      name: `WS event ${type} (${count})`,
      compared: [],
      ignored: { path: '', kind: 'extra', message: 'An event type the app does not route.' },
    });
  }
  return answers;
}

/** Reads every route and the socket, then checks each answer. */
export async function runContractCheck(target: ContractTarget): Promise<CheckResult[]> {
  const answers = [...(await readRoutes(target)), ...(await readSocket(target))];
  const typed = answers.flatMap((answer) => (answer.typed ? [answer.typed] : []));
  const problems = checkTypes(typed);
  return answers.map(({ name, typed: value, fixture, compared, failure, ignored }) => ({
    name,
    failure,
    types: ignored ? [ignored] : value ? problems[typed.indexOf(value)] : [],
    fixture:
      fixture === undefined || failure
        ? null
        : compareShapes(shapeOf(fixture), shapeOf(...compared)),
  }));
}
