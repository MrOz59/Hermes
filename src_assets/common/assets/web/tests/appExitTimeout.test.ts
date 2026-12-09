import { describe, expect, it } from 'bun:test'
import { defaultExitTimeout, normalizeExitTimeout } from '../appExitTimeout'

describe('app exit timeout', () => {
  it('keeps 0, which terminates the app immediately', () => {
    expect(normalizeExitTimeout(0)).toBe(0)
    expect(normalizeExitTimeout('0')).toBe(0)
  })

  it('keeps positive values', () => {
    expect(normalizeExitTimeout(12)).toBe(12)
    expect(normalizeExitTimeout('30')).toBe(30)
    expect(normalizeExitTimeout('7.9')).toBe(7)
  })

  it('saves negative values as 0, which the server treats the same way', () => {
    expect(normalizeExitTimeout(-1)).toBe(0)
    expect(normalizeExitTimeout('-5')).toBe(0)
  })

  it('falls back to the default when the field is blank or unreadable', () => {
    expect(defaultExitTimeout).toBe(5)
    expect(normalizeExitTimeout('')).toBe(5)
    expect(normalizeExitTimeout(undefined)).toBe(5)
    expect(normalizeExitTimeout(null)).toBe(5)
    expect(normalizeExitTimeout('abc')).toBe(5)
  })
})
