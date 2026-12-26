import { test } from 'node:test'
import assert from 'node:assert/strict'
import { iconIds, icons } from '../src/icons.ts'
import { iconSprite } from '../icon-sprite.mjs'

test('native symbols preserve view boxes, date variants and priority colors without inline styles', () => {
  const sprite = iconSprite()
  const symbols = [...sprite.matchAll(/<symbol id="kl-([\w-]+)"/g)].map(match => match[1])
  assert.equal(symbols.length, iconIds.size)
  assert.deepEqual(new Set(symbols), iconIds)
  assert.equal(icons.tasks, 'list-sidebar')
  assert.match(sprite, /id="kl-list-sidebar" viewBox="0 0 28 28" fill="currentColor"/)
  assert.match(sprite, /id="kl-md-tl-text" viewBox="0 0 16 16"/)
  assert.match(sprite, /id="kl-priority-3"[^]*?fill="#D52B25"/)
  assert.doesNotMatch(sprite, /<style|<script|<foreignObject|\shref=/i)
  for (let i = 1; i <= 31; i++) assert.ok(iconIds.has(`today-icon-${i}`))
})
