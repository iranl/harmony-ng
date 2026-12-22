// Pure path helpers shared by the route table and the hash router. Keeping them free of
// browser APIs makes every matching rule testable without a DOM.

export interface RouteParams {
  readonly [name: string]: string;
}

/**
 * Turns a hash (`#/devices/tv-1?tab=commands`), a hashless path (`/devices/tv-1`) or an URL
 * fragment into a normalized path: always leading slash, no query string, no trailing slash.
 */
export function normalizePath(input: string): string {
  const withoutHash = input.startsWith('#') ? input.slice(1) : input;
  const withoutQuery = withoutHash.split('?')[0] ?? '';
  const withLeadingSlash = withoutQuery.startsWith('/') ? withoutQuery : `/${withoutQuery}`;
  const trimmed = withLeadingSlash.replace(/\/+$/, '');
  return trimmed === '' ? '/' : trimmed;
}

function segments(path: string): string[] {
  const normalized = normalizePath(path);
  return normalized === '/' ? [] : normalized.split('/').filter(Boolean);
}

/**
 * Matches a path against a pattern. A segment that starts with `:` captures one parameter and
 * the value is percent-decoded. Returns the captured parameters, or `null` when it does not
 * match.
 */
export function matchPath(pattern: string, path: string): RouteParams | null {
  const patternSegments = segments(pattern);
  const pathSegments = segments(path);

  if (patternSegments.length !== pathSegments.length) {
    return null;
  }

  const params: Record<string, string> = {};

  for (let index = 0; index < patternSegments.length; index += 1) {
    const patternSegment = patternSegments[index];
    const pathSegment = pathSegments[index];
    if (patternSegment === undefined || pathSegment === undefined) {
      return null;
    }

    if (patternSegment.startsWith(':')) {
      const name = patternSegment.slice(1);
      if (name === '' || pathSegment === '') {
        return null;
      }
      try {
        params[name] = decodeURIComponent(pathSegment);
      } catch {
        return null;
      }
    } else if (patternSegment !== pathSegment) {
      return null;
    }
  }

  return params;
}

/**
 * Fills the `:param` segments of a path pattern with captured values. Unknown parameters are
 * left in place, which makes a malformed link visible instead of silently dropping a segment.
 */
export function fillPattern(pattern: string, params: RouteParams): string {
  const filled = normalizePath(pattern)
    .split('/')
    .map((segment) => {
      if (!segment.startsWith(':')) {
        return segment;
      }
      const value = params[segment.slice(1)];
      return value === undefined ? segment : encodeURIComponent(value);
    })
    .join('/');

  return filled === '' ? '/' : filled;
}
