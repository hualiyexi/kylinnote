// Keep the Web editor on the same deliberately small recurrence contract as
// src/domain/Recurrence.cpp. Unsupported RRULE extensions must be rejected
// before a PATCH is sent.

const WEEKDAYS = ['MO', 'TU', 'WE', 'TH', 'FR', 'SA', 'SU'] as const
const FREQUENCIES = ['DAILY', 'WEEKLY', 'MONTHLY', 'YEARLY'] as const

type Frequency = (typeof FREQUENCIES)[number]

interface ParsedRule {
  kind: 'none' | 'rrule' | 'forgetting'
  frequency?: Frequency
  interval?: number
  byDay?: string[]
  skipHoliday?: boolean
  skipWeekend?: boolean
  skipOfficialWorkday?: boolean
  cycle?: number
}

function parseInteger(text: string, min: number, max: number): number | null {
  if (!/^(?:0|[1-9]\d*)$/.test(text)) return null
  const value = Number(text)
  if (!Number.isSafeInteger(value) || value < min || value > max) return null
  return value
}

function splitParts(value: string): string[] | null {
  const parts = value.split(';')
  return parts.some(part => !part) ? null : parts
}

function parseRrule(body: string, parsed: ParsedRule): boolean {
  const parts = splitParts(body)
  if (!parts) return false
  const seen = new Set<string>()
  for (const part of parts) {
    const equals = part.indexOf('=')
    if (equals <= 0 || equals === part.length - 1) return false
    const key = part.slice(0, equals).toUpperCase()
    const value = part.slice(equals + 1).toUpperCase()
    if (seen.has(key)) return false
    seen.add(key)
    if (key === 'FREQ') {
      if (!(FREQUENCIES as readonly string[]).includes(value)) return false
      parsed.frequency = value as Frequency
    } else if (key === 'INTERVAL') {
      const interval = parseInteger(value, 1, 999)
      if (interval == null) return false
      parsed.interval = interval
    } else if (key === 'BYDAY') {
      const days = value.split(',')
      if (days.some(day => !(WEEKDAYS as readonly string[]).includes(day))) return false
      if (new Set(days).size !== days.length) return false
      parsed.byDay = [...days].sort((a, b) => WEEKDAYS.indexOf(a as never) - WEEKDAYS.indexOf(b as never))
    } else if (key === 'TT_SKIP') {
      const tokens = value.split(',')
      if (tokens.some(token => !token) || new Set(tokens).size !== tokens.length) return false
      if (tokens.length === 1 && tokens[0] === 'HOLIDAY') {
        parsed.skipHoliday = true
      } else if (tokens.length === 1 && tokens[0] === 'OFFICIAL_WORKDAY') {
        parsed.skipOfficialWorkday = true
      } else if (tokens.length === 2 && tokens.includes('HOLIDAY') && tokens.includes('WEEKEND')) {
        parsed.skipHoliday = true
        parsed.skipWeekend = true
      } else {
        return false
      }
    } else {
      return false
    }
  }
  if (!parsed.frequency) return false
  if (parsed.byDay && parsed.frequency !== 'WEEKLY') return false
  parsed.kind = 'rrule'
  return true
}

function parseErule(body: string, parsed: ParsedRule): boolean {
  const parts = splitParts(body)
  if (!parts) return false
  const seen = new Set<string>()
  for (const part of parts) {
    const equals = part.indexOf('=')
    if (equals <= 0 || equals === part.length - 1) return false
    const key = part.slice(0, equals).toUpperCase()
    const value = part.slice(equals + 1).toUpperCase()
    if (seen.has(key)) return false
    seen.add(key)
    if (key === 'NAME') {
      if (value !== 'FORGETTINGCURVE') return false
    } else if (key === 'CYCLE') {
      const cycle = parseInteger(value, 0, 999999999)
      if (cycle == null) return false
      parsed.cycle = cycle
    } else {
      return false
    }
  }
  if (!seen.has('NAME') || parsed.cycle == null) return false
  parsed.kind = 'forgetting'
  return true
}

function parseRecurrence(rule: string): ParsedRule | null {
  const value = rule.trim()
  if (!value || value === 'none') return { kind: 'none' }
  if (value === 'daily' || value === 'weekly' || value === 'monthly' || value === 'yearly') {
    return { kind: 'rrule', frequency: value.toUpperCase() as Frequency, interval: 1 }
  }
  const parsed: ParsedRule = { kind: 'none' }
  if (/^RRULE:/i.test(value)) return parseRrule(value.slice(6), parsed) ? parsed : null
  if (/^ERULE:/i.test(value)) return parseErule(value.slice(6), parsed) ? parsed : null
  if (/^NAME=/i.test(value)) return parseErule(value, parsed) ? parsed : null
  if (/^FREQ=/i.test(value)) return parseRrule(value, parsed) ? parsed : null
  return null
}

/** Storage form without RRULE:/ERULE: prefixes, or null when unsupported. */
export function canonicalRecurrence(rule: string): string | null {
  const parsed = parseRecurrence(rule)
  if (!parsed) return null
  if (parsed.kind === 'none') return ''
  if (parsed.kind === 'forgetting') return `NAME=FORGETTINGCURVE;CYCLE=${parsed.cycle}`
  const parts = [`FREQ=${parsed.frequency}`, `INTERVAL=${parsed.interval ?? 1}`]
  if (parsed.byDay && parsed.byDay.length) parts.push(`BYDAY=${parsed.byDay.join(',')}`)
  if (parsed.skipOfficialWorkday) parts.push('TT_SKIP=OFFICIAL_WORKDAY')
  else if (parsed.skipHoliday) parts.push(parsed.skipWeekend ? 'TT_SKIP=HOLIDAY,WEEKEND' : 'TT_SKIP=HOLIDAY')
  return parts.join(';')
}

export function isSupportedRecurrence(rule: string): boolean {
  return parseRecurrence(rule) != null
}
