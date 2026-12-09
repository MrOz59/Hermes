import { describe, expect, it } from 'bun:test'
import { sortAppsByName } from '../appOrder'

function apps(...names: string[]) {
  return names.map((name, index) => ({ name, uuid: `uuid-${index}` }))
}

function names(list: { name: string }[]) {
  return list.map(app => app.name)
}

describe('alphabetize apps', () => {
  it('reports no change for a list that is already in order', () => {
    const list = apps('Desktop', 'Steam Big Picture', 'Terminal')
    expect(sortAppsByName(list)).toBe(false)
    expect(names(list)).toEqual(['Desktop', 'Steam Big Picture', 'Terminal'])
  })

  it('reports a change when sorting moved something', () => {
    const list = apps('Terminal', 'Desktop', 'Steam Big Picture')
    expect(sortAppsByName(list)).toBe(true)
    expect(names(list)).toEqual(['Desktop', 'Steam Big Picture', 'Terminal'])
  })

  // The old check summed comparator results and called the list ordered when
  // the sum was length - 1. Which pairs a sort compares is up to the engine;
  // with Bun's sort these four apps summed to 3 although the order changed.
  it('reports a change the comparator-sum check missed', () => {
    const list = apps('A', 'C', 'B', 'D')
    expect(sortAppsByName(list)).toBe(true)
    expect(names(list)).toEqual(['A', 'B', 'C', 'D'])
  })

  // Equal names compare as 0, so the old sum could never reach length - 1 for
  // an ordered list containing duplicates.
  it('reports no change for an ordered list with duplicate names', () => {
    const list = apps('Alpha', 'Game', 'Game')
    expect(sortAppsByName(list)).toBe(false)
  })

  it('keeps apps with the same name in their existing order', () => {
    const list = apps('Game', 'Game', 'Alpha')
    expect(sortAppsByName(list)).toBe(true)
    expect(list.map(app => app.uuid)).toEqual(['uuid-2', 'uuid-0', 'uuid-1'])
    expect(sortAppsByName(list)).toBe(false)
  })

  it('handles empty and single-app lists', () => {
    expect(sortAppsByName([])).toBe(false)
    expect(sortAppsByName(apps('Desktop'))).toBe(false)
  })
})
