import test from 'node:test'
import assert from 'node:assert/strict'
import { boardDetailRect } from '../src/boardDetail.ts'

test('board detail uses the side of the card and flips near the right edge', () => {
  assert.deepEqual(boardDetailRect(1440, 960, { left: 280, right: 540, top: 180 }),
    { left: 552, top: 180, width: 400, height: 328, narrow: false })
  assert.deepEqual(boardDetailRect(1440, 600, { left: 1160, right: 1420, top: 580 }),
    { left: 748, top: 260, width: 400, height: 328, narrow: false })
})

test('board detail is centered on narrow screens and never taller than the viewport', () => {
  assert.deepEqual(boardDetailRect(390, 420, { left: 30, right: 270, top: 330 }),
    { left: 12, top: 12, width: 366, height: 396, narrow: true })
  assert.deepEqual(boardDetailRect(1280, 300),
    { left: 440, top: 12, width: 400, height: 276, narrow: false })
})
