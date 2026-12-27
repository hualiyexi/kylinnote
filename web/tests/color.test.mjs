import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import {
  PRESET_COLORS, PRESET_GROUPS, QUICK_COLORS, hexToHsv, hsvToHex, normalizeHex, quickColorName,
} from '../src/color.ts'

const channels = hex => [1, 3, 5].map(offset => parseInt(hex.slice(offset, offset + 2), 16))

test('hex normalisation accepts only an opaque six digit colour', () => {
  assert.equal(normalizeHex(''), '')
  assert.equal(normalizeHex('#FF6161'), '#FF6161')
  assert.equal(normalizeHex('ff6161'), '#FF6161')
  assert.equal(normalizeHex(' #Ff6161 '), '#FF6161')
  for (const bad of ['#FF6', 'FF6', '#FFGGBB', '#FF6161CC', 'red', null, undefined, 255, {}]) {
    assert.equal(normalizeHex(bad), '', String(bad))
  }
  assert.equal(quickColorName('#ff6161'), '红色')
  assert.equal(quickColorName('#6E75F4'), '紫色')
  assert.equal(quickColorName('#F68F8A'), '')
})

test('HSV and HEX conversions follow QColor ranges and rounding', () => {
  assert.equal(hsvToHex(0, 255, 255), '#FF0000')
  assert.equal(hsvToHex(120, 255, 255), '#00FF00')
  assert.equal(hsvToHex(240, 255, 255), '#0000FF')
  assert.equal(hsvToHex(0, 0, 255), '#FFFFFF')
  assert.equal(hsvToHex(0, 0, 0), '#000000')
  assert.equal(hsvToHex(210, 170, 170), '#3971AA')
  // Hue wraps and out-of-range components clamp instead of producing invalid output.
  assert.equal(hsvToHex(360, 255, 255), '#FF0000')
  assert.equal(hsvToHex(-240, 255, 255), '#00FF00')
  assert.equal(hsvToHex(-60, 255, 255), '#FF00FF')
  assert.equal(hsvToHex(120, 999, -5), '#000000')
  assert.deepEqual(hexToHsv('#3971AA'), { h: 210, s: 170, v: 170 })
  assert.deepEqual(hexToHsv('#FF6161'), { h: 0, s: 158, v: 255 })
  assert.deepEqual(hexToHsv('4ca1ff'), { h: 212, s: 179, v: 255 })
  // Achromatic colours keep hue 0, matching the Qt picker's mapping of QColor::hue() == -1.
  assert.deepEqual(hexToHsv('#FFFFFF'), { h: 0, s: 0, v: 255 })
  assert.deepEqual(hexToHsv('#000000'), { h: 0, s: 0, v: 0 })
  assert.deepEqual(hexToHsv('#808080'), { h: 0, s: 0, v: 128 })
  assert.equal(hexToHsv('#12'), null)
  assert.equal(hexToHsv(undefined), null)
})

test('HSV round trips stay stable enough that the picker never drifts visibly', () => {
  // Every quick and preset colour comes back within one channel step, so the
  // component commits the exact typed hex until the user touches an HSV control.
  for (const hex of [...QUICK_COLORS, ...PRESET_COLORS]) {
    const { h, s, v } = hexToHsv(hex)
    const back = hsvToHex(h, s, v)
    const deviation = Math.max(...channels(hex).map((channel, index) => Math.abs(channel - channels(back)[index])))
    assert.ok(deviation <= 1, `${hex} -> ${back}`)
  }
  for (let h = 0; h < 360; h += 1) {
    for (const s of [0, 1, 17, 51, 128, 200, 254, 255]) {
      for (const v of [0, 1, 64, 129, 200, 255]) {
        const hex = hsvToHex(h, s, v)
        assert.match(hex, /^#[0-9A-F]{6}$/)
        const back = hexToHsv(hex)
        assert.equal(back.v, v, hex)
        // Hue and saturation only survive integer-degree HSV for vivid colours;
        // faint ones still round trip to the same RGB within one channel step.
        if (s >= 128 && v >= 128) {
          assert.ok(Math.abs(back.s - s) <= 1, hex)
          const turn = Math.abs(back.h - h)
          assert.ok(Math.min(turn, 360 - turn) <= 1, hex)
        }
        const again = hsvToHex(back.h, back.s, back.v)
        const deviation = Math.max(...channels(hex).map((channel, index) => Math.abs(channel - channels(again)[index])))
        assert.ok(deviation <= 1, `${h},${s},${v}: ${hex} -> ${again}`)
      }
    }
  }
})

test('the seven quick colours and five Qt preset groups are the approved snapshot', () => {
  assert.deepEqual(QUICK_COLORS, ['#FF6161', '#FFAC38', '#FFD324', '#E6EA49', '#35D870', '#4CA1FF', '#6E75F4'])
  assert.deepEqual(PRESET_GROUPS.map(group => group.title), ['马卡龙', '莫兰迪', '洛可可', '经典', '孟菲斯'])
  assert.deepEqual(PRESET_GROUPS.map(group => group.colors), [
    ['#F68F8A', '#F8C3B2', '#FCDEAA', '#C2DED0', '#63C5D2', '#6FAAF3', '#C09EEB', '#F678AC'],
    ['#D27762', '#F7C989', '#DCDE6B', '#A7C9B9', '#7BCAD3', '#86A9DE', '#AD94C7', '#C77B9B'],
    ['#BE7471', '#DD882E', '#E3CE7B', '#76A692', '#5DAF9C', '#4682B4', '#838BB0', '#CB8A90'],
    ['#EC6666', '#F2B04B', '#FFD966', '#DDE358', '#5DD1A8', '#4AA6EF', '#CF66F7', '#ED70A5'],
    ['#EF2D24', '#FF7D5D', '#FFD457', '#02DBB2', '#34BAC5', '#8C5EFA', '#CE89FE', '#F964C2'],
  ])
  assert.equal(PRESET_COLORS.length, 40)
  assert.deepEqual(PRESET_COLORS, PRESET_GROUPS.flatMap(group => group.colors))
  // Presets are custom colours, so picking one always backfills the custom entry.
  for (const hex of [...QUICK_COLORS, ...PRESET_COLORS]) assert.equal(normalizeHex(hex), hex)
  assert.equal(new Set(PRESET_COLORS).size, 40)
  assert.equal(new Set([...QUICK_COLORS, ...PRESET_COLORS]).size, 47)
})

test('preset groups still mirror src/ui/ColorPickerPopup.cpp', () => {
  const source = readFileSync(new URL('../../src/ui/ColorPickerPopup.cpp', import.meta.url), 'utf8')
  const block = source.slice(source.indexOf('kPresetGroups[] = {'))
  const groups = [...block.matchAll(/\{\s*"([^"]*)",\s*\{([^}]*)\}\s*\}/g)].map(([, title, list]) => ({
    title, colors: [...list.matchAll(/"(#[0-9A-Fa-f]{6})"/g)].map(match => match[1].toUpperCase()),
  }))
  assert.equal(groups.length, 5)
  assert.deepEqual(groups, PRESET_GROUPS.map(group => ({ title: group.title, colors: [...group.colors] })))
})
