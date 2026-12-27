import assert from 'node:assert/strict'
import { test } from 'node:test'
import { canonicalRecurrence, isSupportedRecurrence } from '../src/recurrence.ts'

test('accepts the complete supported shorthand and RRULE family', () => {
  for (const rule of [
    'none', '', 'daily', 'weekly', 'monthly', 'yearly',
    'RRULE:FREQ=DAILY', 'RRULE:FREQ=WEEKLY;INTERVAL=2', 'RRULE:FREQ=MONTHLY;INTERVAL=999',
    'RRULE:FREQ=YEARLY;INTERVAL=3', 'FREQ=WEEKLY;INTERVAL=999',
    'RRULE:FREQ=WEEKLY;INTERVAL=1;BYDAY=MO,TU,WE,TH,FR',
    'RRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=SU,MO,WE',
    'RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY',
    'RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=HOLIDAY,WEEKEND',
    'RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=WEEKEND,HOLIDAY',
    'RRULE:FREQ=DAILY;INTERVAL=1;TT_SKIP=OFFICIAL_WORKDAY',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=0',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=12',
    'NAME=FORGETTINGCURVE;CYCLE=3',
    'ERULE:CYCLE=2;NAME=FORGETTINGCURVE',
  ]) {
    assert.equal(isSupportedRecurrence(rule), true, rule)
  }
})

test('rejects unknown extensions, bad intervals, unsupported skips and malformed ERULE', () => {
  for (const rule of [
    'RRULE:FREQ=DAILY;COUNT=3',
    'RRULE:FREQ=DAILY;UNTIL=20270101T000000Z',
    'RRULE:FREQ=DAILY;INTERVAL=0',
    'RRULE:FREQ=DAILY;INTERVAL=1000',
    'RRULE:FREQ=DAILY;INTERVAL=01',
    'RRULE:FREQ=DAILY;INTERVAL=',
    'RRULE:FREQ=DAILY;',
    'RRULE:FREQ=DAILY;FREQ=WEEKLY',
    'RRULE:FREQ=DAILY;BYDAY=MO',
    'RRULE:FREQ=WEEKLY;BYDAY=MO,MO',
    'RRULE:FREQ=WEEKLY;BYDAY=XX',
    'RRULE:FREQ=WEEKLY;BYDAY=',
    'RRULE:FREQ=DAILY;TT_SKIP=WEEKEND',
    'RRULE:FREQ=DAILY;TT_SKIP=HOLIDAY,HOLIDAY',
    'RRULE:FREQ=DAILY;TT_SKIP=HOLIDAY,WEEKEND,OFFICIAL_WORKDAY',
    'RRULE:FREQ=DAILY;TT_SKIP=OFFICIAL_WORKDAY,HOLIDAY',
    'ERULE:NAME=FORGETTINGCURVE',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=-1',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=01',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=',
    'ERULE:NAME=OTHER;CYCLE=1',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=1;BYDATE=20260101',
    'ERULE:NAME=FORGETTINGCURVE;CYCLE=1;FREQ=DAILY',
    'RRULE:FREQ=DAILY;ERULE=NAME=FORGETTINGCURVE;CYCLE=1',
    'yearly2',
  ]) {
    assert.equal(isSupportedRecurrence(rule), false, rule)
  }
})

test('canonical storage drops prefixes and stabilizes ordering', () => {
  assert.equal(canonicalRecurrence('daily'), 'FREQ=DAILY;INTERVAL=1')
  assert.equal(canonicalRecurrence('RRULE:FREQ=YEARLY'), 'FREQ=YEARLY;INTERVAL=1')
  assert.equal(canonicalRecurrence('RRULE:FREQ=MONTHLY;INTERVAL=2'), 'FREQ=MONTHLY;INTERVAL=2')
  assert.equal(
    canonicalRecurrence('RRULE:TT_SKIP=WEEKEND,HOLIDAY;BYDAY=SU,MO;FREQ=WEEKLY;INTERVAL=2'),
    'FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,SU;TT_SKIP=HOLIDAY,WEEKEND',
  )
  assert.equal(canonicalRecurrence('RRULE:FREQ=DAILY;TT_SKIP=OFFICIAL_WORKDAY'), 'FREQ=DAILY;INTERVAL=1;TT_SKIP=OFFICIAL_WORKDAY')
  assert.equal(canonicalRecurrence('ERULE:NAME=FORGETTINGCURVE;CYCLE=5'), 'NAME=FORGETTINGCURVE;CYCLE=5')
  assert.equal(canonicalRecurrence('none'), '')
  assert.equal(canonicalRecurrence('RRULE:FREQ=DAILY;COUNT=2'), null)
})
