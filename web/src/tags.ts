import { pinyin } from 'pinyin-pro'

export const TAG_DELIMITERS = ',，;；'
export const TAG_DELIMITER_RE = /[,，;；]/
export const TRAILING_TAG_DELIMITER_RE = /[,，;；]\s*$/

/** Case-insensitive lookup key for a tag. */
export function tagKey(value: string): string {
  return value.trim().toLowerCase()
}

/** Stable palette slot: colors belong to names, not to rows or insertion order. */
export function tagTone(value: string): number {
  const key = tagKey(value)
  let hash = 0x811c9dc5
  for (let index = 0; index < key.length; index += 1)
    hash = Math.imul(hash ^ key.charCodeAt(index), 0x01000193)
  return (hash >>> 0) % 7
}

/** Split comma/semicolon separated input (ASCII and Chinese punctuation). */
export function splitTags(value: string): string[] {
  if (!value) return []
  return value.split(TAG_DELIMITER_RE).map(tag => tag.trim()).filter(Boolean)
}

/**
 * Trim, drop empty entries and remove case-insensitive duplicates.
 * The first spelling and the input order are kept.
 */
export function normalizeTags(values: readonly string[]): string[] {
  const result: string[] = []
  const seen = new Set<string>()
  for (const value of values) {
    const tag = value.trim()
    if (!tag) continue
    const key = tag.toLowerCase()
    if (seen.has(key)) continue
    seen.add(key)
    result.push(tag)
  }
  return result
}

/** Parse a stored comma-separated draft (or null) into normalized tags. */
export function parseTags(value: string | null | undefined): string[] {
  return normalizeTags(splitTags(value || ''))
}

export function hasTag(tags: readonly string[], candidate: string): boolean {
  const key = tagKey(candidate)
  if (!key) return false
  return tags.some(tag => tagKey(tag) === key)
}

/**
 * Merge one string (possibly delimiter separated) or a list of tags into
 * existing tags, trimming and skipping case-insensitive duplicates.
 */
export function addTags(tags: readonly string[], candidates: string | readonly string[]): string[] {
  const incoming = typeof candidates === 'string' ? splitTags(candidates) : candidates
  return normalizeTags([...tags, ...Array.from(incoming)])
}

export function removeTagAt(tags: readonly string[], index: number): string[] {
  if (!Number.isInteger(index) || index < 0 || index >= tags.length) return normalizeTags(tags)
  return normalizeTags(tags.filter((_, position) => position !== index))
}

/** Compare two lists after normalization (trim + case-insensitive dedupe). */
export function sameTags(left: readonly string[], right: readonly string[]): boolean {
  const first = normalizeTags(left)
  const second = normalizeTags(right)
  if (first.length !== second.length) return false
  for (let index = 0; index < first.length; index += 1) {
    if (first[index] !== second[index]) return false
  }
  return true
}

/** Serialize tags for the existing `detailInputs.tag` string draft. */
export function formatTags(tags: readonly string[]): string {
  return normalizeTags(tags).join(', ')
}

const phonetics = new Map<string, readonly string[]>()

function matchesPinyin(tag: string, query: string): boolean {
  if (!/^[a-z0-9ü\s'-]+$/i.test(query) || !/[\u3400-\u9fff]/.test(tag)) return false
  const needle = query.replace(/[\s'-]+/g, '').replace(/ü/g, 'v')
  if (!needle) return false
  let spellings = phonetics.get(tag)
  if (!spellings) {
    const syllables = pinyin(tag, { toneType: 'none', type: 'array', v: true })
    spellings = [syllables.join(''), syllables.map(part => part[0] || '').join('')]
      .map(value => value.toLowerCase().replace(/[\s'-]+/g, ''))
    if (phonetics.size >= 4096) phonetics.clear()
    phonetics.set(tag, spellings)
  }
  return spellings.some(value => value.includes(needle))
}

/** Match literal text, unaccented pinyin, or pinyin initials. Keep input order. */
export function suggestTags(
  suggestions: readonly string[],
  selected: readonly string[],
  query: string,
  limit = 0,
): string[] {
  const used = new Set(normalizeTags(selected).map(tag => tag.toLowerCase()))
  const needle = query.trim().toLowerCase()
  const seen = new Set<string>()
  const result: string[] = []
  for (const raw of suggestions) {
    const tag = raw.trim()
    if (!tag) continue
    const key = tag.toLowerCase()
    if (used.has(key) || seen.has(key)) continue
    if (needle && !key.includes(needle) && !matchesPinyin(tag, needle)) continue
    seen.add(key)
    result.push(tag)
    if (limit > 0 && result.length >= limit) break
  }
  return result
}
