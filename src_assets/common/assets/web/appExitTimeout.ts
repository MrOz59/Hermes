/**
 * How the Apps page turns the Exit Timeout field into the value it saves.
 *
 * The server waits `exit-timeout` seconds for an app to close gracefully and
 * terminates it straight away when the value is zero or negative. A blank or
 * unreadable field means "unset", which the server and the help text both treat
 * as the 5 second default.
 */
export const defaultExitTimeout = 5

export function normalizeExitTimeout(value: unknown): number {
  const seconds = Number.parseInt(String(value ?? ''), 10)
  if (Number.isNaN(seconds)) {
    return defaultExitTimeout
  }
  // Negative values mean the same as 0 to the server; save the form's minimum.
  return Math.max(0, seconds)
}
