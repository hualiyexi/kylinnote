import assert from 'node:assert/strict'
import { test } from 'node:test'
import { copyText } from '../src/clipboard.ts'

function browserGlobals(t, { writeText, copyResult = true, copyThrows = false } = {}) {
  const navigatorDescriptor = Object.getOwnPropertyDescriptor(globalThis, 'navigator')
  const documentDescriptor = Object.getOwnPropertyDescriptor(globalThis, 'document')
  const field = {
    value: '', style: {}, attributes: {}, selected: false, range: null, removed: false,
    setAttribute(name, value) { this.attributes[name] = value },
    select() { this.selected = true },
    setSelectionRange(start, end) { this.range = [start, end] },
    remove() { this.removed = true },
  }
  const calls = []
  Object.defineProperty(globalThis, 'navigator', {
    configurable: true,
    value: { clipboard: writeText ? { writeText } : undefined },
  })
  Object.defineProperty(globalThis, 'document', {
    configurable: true,
    value: {
      body: { appendChild(element) { calls.push(['append', element]) } },
      createElement(name) { calls.push(['create', name]); return field },
      execCommand(command) {
        calls.push(['copy', command])
        if (copyThrows) throw new Error('denied')
        return copyResult
      },
    },
  })
  t.after(() => {
    if (navigatorDescriptor) Object.defineProperty(globalThis, 'navigator', navigatorDescriptor)
    else delete globalThis.navigator
    if (documentDescriptor) Object.defineProperty(globalThis, 'document', documentDescriptor)
    else delete globalThis.document
  })
  return { field, calls }
}

test('clipboard API copies exact text without creating a fallback field', async t => {
  let written = ''
  const { calls } = browserGlobals(t, { async writeText(text) { written = text } })
  assert.equal(await copyText('kl:00000000-0000-0000-0000-000000000001'), true)
  assert.equal(written, 'kl:00000000-0000-0000-0000-000000000001')
  assert.equal(calls.length, 0)
})

test('Chrome 78 fallback selects the full value and always removes the field', async t => {
  const { field, calls } = browserGlobals(t, {
    async writeText() { throw new Error('permission denied') },
  })
  const text = 'kl:abc-任务'
  assert.equal(await copyText(text), true)
  assert.equal(field.value, text)
  assert.equal(field.attributes.readonly, '')
  assert.equal(field.selected, true)
  assert.deepEqual(field.range, [0, text.length])
  assert.equal(field.removed, true)
  assert.ok(calls.some(call => call[0] === 'copy' && call[1] === 'copy'))
})

test('a throwing clipboard command reports failure and cleans up', async t => {
  const { field } = browserGlobals(t, { copyThrows: true })
  assert.equal(await copyText('kl:failure'), false)
  assert.equal(field.removed, true)
})

test('a rejected clipboard command reports failure and cleans up', async t => {
  const { field } = browserGlobals(t, { copyResult: false })
  assert.equal(await copyText('kl:failure'), false)
  assert.equal(field.removed, true)
})
