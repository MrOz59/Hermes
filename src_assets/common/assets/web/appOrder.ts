/**
 * The Apps page's "Alphabetize" action.
 *
 * Whether the list was already in order is decided by comparing the order
 * before and after sorting. Summing the comparator's results, as this used to
 * do, depends on which pairs the sort happens to compare and on
 * `localeCompare` returning exactly -1/0/1, so it could report an unsorted
 * list as already ordered and hide "Save order".
 */
export function sortAppsByName<T extends { name: string }>(apps: T[]): boolean {
  const before = apps.slice()
  apps.sort((a, b) => a.name.localeCompare(b.name))
  return apps.some((app, index) => app !== before[index])
}
