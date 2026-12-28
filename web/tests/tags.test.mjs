import assert from 'node:assert/strict'
import { test } from 'node:test'
import {
  TAG_DELIMITERS, TRAILING_TAG_DELIMITER_RE, addTags, formatTags, hasTag,
  normalizeTags, parseTags, removeTagAt, sameTags, splitTags, suggestTags, tagKey, tagTone,
} from '../src/tags.ts'

test('splits ASCII and Chinese comma/semicolon delimiters and trims empty parts', () => {
  assert.equal(TAG_DELIMITERS, ',，;；')
  assert.deepEqual(splitTags('工作,本周，重要；紧急; , 工作'), ['工作', '本周', '重要', '紧急', '工作'])
  assert.deepEqual(splitTags(''), [])
  assert.deepEqual(splitTags('  ， ； '), [])
  assert.equal(TRAILING_TAG_DELIMITER_RE.test('工作，'), true)
  assert.equal(TRAILING_TAG_DELIMITER_RE.test('工作, '), true)
  assert.equal(TRAILING_TAG_DELIMITER_RE.test('工作'), false)
  assert.equal(TRAILING_TAG_DELIMITER_RE.test('工,作'), false)
})

test('normalizes tags with trimming, empty removal and case-insensitive deduplication', () => {
  assert.deepEqual(normalizeTags([' 工作 ', 'Work', '', '  ', 'work', 'WORK', '本周']), ['工作', 'Work', '本周'])
  assert.deepEqual(normalizeTags([]), [])
  assert.equal(tagKey('  Work  '), 'work')
  assert.deepEqual(parseTags(' 工作, Work，work；本周 ; '), ['工作', 'Work', '本周'])
  assert.deepEqual(parseTags(null), [])
  assert.deepEqual(parseTags(undefined), [])
  assert.deepEqual(parseTags(''), [])
})

test('adds tags from text or arrays without case-insensitive duplicates', () => {
  assert.deepEqual(addTags(['工作'], ['Work', ' 工作 ', 'work', ' 本周 ']), ['工作', 'Work', '本周'])
  assert.deepEqual(addTags(['Work'], 'work, 紧急;紧急；'), ['Work', '紧急'])
  assert.deepEqual(addTags(['A'], 'a'), ['A'])
  assert.deepEqual(addTags([], ' , ; '), [])
  assert.deepEqual(addTags(['A'], []), ['A'])
})

test('checks and removes tags case-insensitively', () => {
  assert.equal(hasTag(['Work', '本周'], ' work '), true)
  assert.equal(hasTag(['Work'], 'WORKS'), false)
  assert.equal(hasTag([], '工作'), false)
  assert.equal(hasTag(['工作'], '   '), false)
  assert.deepEqual(removeTagAt(['工作', 'Work', '本周'], 1), ['工作', '本周'])
  assert.deepEqual(removeTagAt(['工作', 'Work', '本周'], 3), ['工作', 'Work', '本周'])
  assert.deepEqual(removeTagAt(['工作', 'Work', '本周'], -1), ['工作', 'Work', '本周'])
  assert.deepEqual(removeTagAt(['Work', 'work', ' 本周 '], 0), ['work', '本周'])
})

test('compares and serializes tags after normalization', () => {
  assert.equal(sameTags(['工作', 'Work'], [' 工作 ', 'Work', 'work']), true)
  assert.equal(sameTags(['工作', 'Work'], ['Work', '工作']), false)
  assert.equal(sameTags([], ['', '  ']), true)
  assert.equal(formatTags([' 工作 ', 'Work', 'work', '本周']), '工作, Work, 本周')
  assert.equal(formatTags([]), '')
})

test('suggests matching unused tags case-insensitively in the supplied order', () => {
  const suggestions = ['工作', 'Work', '工作安排', 'work plan', '本周', ' 工作 ']
  assert.deepEqual(suggestTags(suggestions, ['work'], '工'), ['工作', '工作安排'])
  assert.deepEqual(suggestTags(suggestions, [], 'WORK'), ['Work', 'work plan'])
  assert.deepEqual(suggestTags(suggestions, ['Work'], ''), ['工作', '工作安排', 'work plan', '本周'])
  assert.deepEqual(suggestTags(suggestions, ['work'], 'PLAN'), ['work plan'])
  assert.deepEqual(suggestTags(suggestions, [], '不存在'), [])
  assert.deepEqual(suggestTags(suggestions, [], '', 2), ['工作', 'Work'])
  assert.deepEqual(suggestTags(['  ', 'a', 'A', 'ab'], [], 'a'), ['a', 'ab'])
})

test('assigns stable palette slots independent of case, whitespace and tag order', () => {
  assert.equal(tagTone('  Work  '), tagTone('WORK'))
  const names = ['技术性工作', '邮件', '微信采集', '副本源标签', '收集']
  const tones = names.map(tagTone)
  assert.ok(tones.every(tone => Number.isInteger(tone) && tone >= 0 && tone < 7))
  assert.ok(new Set(tones).size >= 3)
  assert.deepEqual(names.slice().reverse().map(tagTone), tones.slice().reverse())
})

test('matches locally stored tags by Chinese, pinyin syllables and initials', () => {
  const tags = ['微信采集', '京剧', '本周', '重庆', 'Work plan']
  assert.deepEqual(suggestTags(tags, [], '采集'), ['微信采集'])
  assert.deepEqual(suggestTags(tags, [], 'cai'), ['微信采集'])
  assert.deepEqual(suggestTags(tags, [], ' WEI XIN '), ['微信采集'])
  assert.deepEqual(suggestTags(tags, [], 'WXCJ'), ['微信采集'])
  assert.deepEqual(suggestTags(tags, [], 'chongqing'), ['重庆'])
  assert.deepEqual(suggestTags(tags, ['微信采集'], 'cai'), [])
  assert.deepEqual(suggestTags(tags, [], 'ce'), [])
})
