import test from 'node:test'
import assert from 'node:assert/strict'
import { parseMarkdown, serializeMarkdown } from '../src/markdown/convert.ts'
import { HIGHLIGHT_TONES, markdownSchema, normalizeHighlightTone } from '../src/markdown/schema.ts'

function roundTrip(source) {
  const output = serializeMarkdown(parseMarkdown(source))
  assert.equal(serializeMarkdown(parseMarkdown(output)), output)
  return output
}

function allMarks(document) {
  const found = []
  document.descendants(node => {
    if (!node.isText) return
    for (const mark of node.marks) found.push({ text: node.text, name: mark.type.name, attrs: mark.attrs })
  })
  return found
}

test('Markdown keeps headings, inline marks and safe links in a structured document', () => {
  const output = roundTrip('## 标题\n\n**粗体** *斜体* ~~删除~~ `代码` [安全](https://example.com)')
  assert.match(output, /^## 标题/)
  assert.match(output, /\*\*粗体\*\*/)
  assert.match(output, /\*斜体\*/)
  assert.match(output, /~~删除~~/)
  assert.match(output, /`代码`/)
  assert.match(output, /\[安全\]\(https:\/\/example\.com\)/)
})

test('Markdown task lists become structured checklist nodes and serialize back', () => {
  const document = parseMarkdown('- [ ] 未完成\n- [x] 已完成 **加粗**')
  assert.equal(document.childCount, 1)
  assert.equal(document.firstChild.type.name, 'bullet_list')
  assert.equal(document.firstChild.childCount, 2)
  assert.equal(document.firstChild.firstChild.type.name, 'list_item')
  assert.equal(document.firstChild.firstChild.attrs.checked, false)
  assert.equal(document.firstChild.lastChild.attrs.checked, true)
  assert.equal(document.firstChild.lastChild.textContent, '已完成 加粗')
  const output = serializeMarkdown(document)
  assert.match(output, /- \[ \] 未完成/)
  assert.match(output, /- \[x\] 已完成 \*\*加粗\*\*/)
  assert.equal(serializeMarkdown(parseMarkdown(output)), output)
})

test('Markdown strips unsafe links and images without dropping visible text', () => {
  const source = '[危险](javascript:alert(1)) [安全](https://example.com) ![图片](https://example.com/a.png)'
  const document = parseMarkdown(source)
  let unsafeLinks = 0
  document.descendants(node => {
    for (const mark of node.marks) if (mark.type.name === 'link' && mark.attrs.href.startsWith('javascript:')) ++unsafeLinks
  })
  assert.equal(unsafeLinks, 0)
  const output = serializeMarkdown(document)
  assert.match(output, /危险/)
  assert.match(output, /\[安全\]\(https:\/\/example\.com\)/)
  assert.ok(!output.includes('![图片]'))
  assert.equal(serializeMarkdown(parseMarkdown(output)), output)
})

test('Markdown raw HTML stays inert text and internal task links remain supported', () => {
  const internal = 'kl:123e4567-e89b-42d3-a456-426614174000'
  const output = roundTrip(`<img src=x onerror=alert(1)>\n\n[任务](${internal})`)
  assert.equal(serializeMarkdown(parseMarkdown(output)), output)
  assert.match(output, /\[任务\]\(kl:/)
  const document = parseMarkdown(output)
  let links = 0
  document.descendants(node => {
    for (const mark of node.marks) if (mark.type.name === 'link') ++links
  })
  assert.equal(links, 1)
})

test('rendered external links are isolated while internal links stay in the application', () => {
  const internal = 'kl:123e4567-e89b-42d3-a456-426614174000'
  const document = parseMarkdown(`[外部](https://example.com) [任务](${internal})`)
  const rendered = []
  document.descendants(node => {
    for (const mark of node.marks) {
      if (mark.type.name === 'link') rendered.push(mark.type.spec.toDOM(mark))
    }
  })
  assert.equal(rendered.length, 2)
  assert.equal(rendered[0][1].target, '_blank')
  assert.equal(rendered[0][1].rel, 'noopener noreferrer')
  assert.equal(rendered[1][1].href, internal)
  assert.equal(rendered[1][1].target, undefined)
})

test('Markdown native underline and highlight tags round trip with validated tones', () => {
  const source = '<u>下划线</u> <mark data-color="yellow">黄色</mark> <mark data-color="green">绿色</mark> <mark data-color="blue">蓝色</mark> <mark data-color="pink">粉色</mark> <mark data-color="purple">紫色</mark>'
  const document = parseMarkdown(source)
  assert.deepEqual(allMarks(document).map(item => [item.text, item.name, item.attrs.tone ?? null]), [
    ['下划线', 'underline', null],
    ['黄色', 'highlight', 'yellow'],
    ['绿色', 'highlight', 'green'],
    ['蓝色', 'highlight', 'blue'],
    ['粉色', 'highlight', 'pink'],
    ['紫色', 'highlight', 'purple'],
  ])
  assert.equal(roundTrip(source), source)

  const nested = '<u><mark data-color="blue">嵌套</mark></u>'
  const nestedDoc = parseMarkdown(nested)
  assert.equal(roundTrip(nested), nested)
  assert.equal(nestedDoc.textContent, '嵌套')
  assert.deepEqual(Array.from(new Set(allMarks(nestedDoc).map(item => item.name))).sort(), ['highlight', 'underline'])
  assert.equal(allMarks(nestedDoc).find(item => item.name === 'highlight').attrs.tone, 'blue')
  assert.equal(serializeMarkdown(parseMarkdown('<mark data-color="blue"><u>嵌套</u></mark>')), nested)

  assert.equal(roundTrip('<u>粗体 **强调** 与 <mark data-color="blue">高亮</mark></u>'), '<u>粗体 **强调** 与 <mark data-color="blue">高亮</mark></u>')
})

test('Markdown reads ++ and == shorthand but saves exact native tags', () => {
  const shorthand = '++下划线++ ==黄色== ==绿色=={green} ==蓝色=={blue} ==粉色=={pink} ==紫色=={purple}'
  const document = parseMarkdown(shorthand)
  assert.deepEqual(allMarks(document).map(item => [item.text, item.name, item.attrs.tone ?? null]), [
    ['下划线', 'underline', null],
    ['黄色', 'highlight', 'yellow'],
    ['绿色', 'highlight', 'green'],
    ['蓝色', 'highlight', 'blue'],
    ['粉色', 'highlight', 'pink'],
    ['紫色', 'highlight', 'purple'],
  ])
  const saved = serializeMarkdown(document)
  assert.equal(saved, '<u>下划线</u> <mark data-color="yellow">黄色</mark> <mark data-color="green">绿色</mark> <mark data-color="blue">蓝色</mark> <mark data-color="pink">粉色</mark> <mark data-color="purple">紫色</mark>')
  assert.equal(saved.includes('++'), false)
  assert.equal(saved.includes('=='), false)
  assert.equal(roundTrip(saved), saved)

  assert.equal(serializeMarkdown(parseMarkdown('==旧黄=={yellow} ==乱码=={orange} ==空==')), '<mark data-color="yellow">旧黄</mark> <mark data-color="yellow">乱码</mark>{orange} <mark data-color="yellow">空</mark>')
  const invalid = parseMarkdown('==乱码=={orange}')
  assert.deepEqual(allMarks(invalid).map(item => [item.text, item.attrs.tone]), [['乱码', 'yellow']])
  assert.equal(invalid.textContent, '乱码{orange}')

  assert.equal(serializeMarkdown(parseMarkdown('**粗体 ++下划==高亮==++**')), '**粗体 <u>下划<mark data-color="yellow">高亮</mark></u>**')
  assert.equal(serializeMarkdown(parseMarkdown('==甲====乙=={green}')), '<mark data-color="yellow">甲</mark><mark data-color="green">乙</mark>')
})

test('Markdown custom marks preserve escaping, nesting, code and safe links', () => {
  assert.equal(roundTrip(String.raw`\+\+not\+\+`), String.raw`\+\+not\+\+`)
  assert.equal(allMarks(parseMarkdown(String.raw`\+\+not\+\+`)).length, 0)
  assert.equal(roundTrip(String.raw`\=\=not\=\=`), String.raw`\=\=not\=\=`)
  assert.equal(allMarks(parseMarkdown(String.raw`\=\=not\=\=`)).length, 0)

  const escapedUnderline = String.raw`\<u>literal\</u>`
  const escapedUnderlineDoc = parseMarkdown(escapedUnderline)
  assert.equal(allMarks(escapedUnderlineDoc).length, 0)
  assert.equal(escapedUnderlineDoc.textContent, '<u>literal</u>')
  assert.equal(roundTrip(escapedUnderline), escapedUnderline)

  const escapedHighlight = String.raw`\<mark data-color="green">literal\</mark>`
  const escapedHighlightDoc = parseMarkdown(escapedHighlight)
  assert.equal(allMarks(escapedHighlightDoc).length, 0)
  assert.equal(escapedHighlightDoc.textContent, '<mark data-color="green">literal</mark>')
  assert.equal(roundTrip(escapedHighlight), escapedHighlight)

  const plain = parseMarkdown('a = b + c')
  assert.equal(allMarks(plain).length, 0)
  assert.equal(serializeMarkdown(plain), 'a = b + c')
  const ambiguous = parseMarkdown('a ++ b == c')
  assert.equal(allMarks(ambiguous).length, 0)
  assert.equal(serializeMarkdown(ambiguous), String.raw`a \+\+ b \=\= c`)
  assert.equal(parseMarkdown(serializeMarkdown(ambiguous)).textContent, 'a ++ b == c')

  const nestedSource = '<u>粗体 **强调** 与 <mark data-color="blue">高亮</mark></u>'
  const nested = parseMarkdown(nestedSource)
  assert.equal(roundTrip(nestedSource), nestedSource)
  const nestedMarks = allMarks(nested)
  assert.equal(nestedMarks.filter(item => item.name === 'underline').map(item => item.text).join(''), '粗体 强调 与 高亮')
  assert.ok(nestedMarks.some(item => item.name === 'strong' && item.text === '强调'))
  assert.ok(nestedMarks.some(item => item.name === 'highlight' && item.attrs.tone === 'blue' && item.text === '高亮'))

  const linkSource = '[<mark data-color="green">链接</mark>](https://example.com/a=b+c)'
  assert.equal(roundTrip(linkSource), linkSource)
  const linked = allMarks(parseMarkdown(linkSource))
  assert.ok(linked.some(item => item.name === 'link' && item.text === '链接'))
  assert.ok(linked.some(item => item.name === 'highlight' && item.attrs.tone === 'green' && item.text === '链接'))

  const codeSpanSource = '`<u>不是下划</u> <mark data-color="yellow">不是高亮</mark> ==也不是==`'
  const codeSpan = parseMarkdown(codeSpanSource)
  assert.deepEqual(Array.from(new Set(allMarks(codeSpan).map(item => item.name))), ['code'])
  assert.equal(roundTrip(codeSpanSource), codeSpanSource)
  const blockSource = '```html\n<u>不是下划</u> <mark data-color="yellow">不是高亮</mark>\n```'
  const block = parseMarkdown(blockSource)
  assert.equal(block.firstChild.type.name, 'code_block')
  assert.equal(allMarks(block).length, 0)
  assert.equal(block.textContent, '<u>不是下划</u> <mark data-color="yellow">不是高亮</mark>')
  assert.equal(roundTrip(blockSource), blockSource)
})

test('native mark whitelist keeps arbitrary HTML inert and requires balanced exact pairs', () => {
  const exactPreserved = [
    '<mark data-color="yellow" onclick="bad()">literal</mark>',
    '<mark data-color="orange">literal</mark>',
    '<u style="color:red" onclick="bad()">literal</u>',
    '<mark data-color="yellow"onclick="bad()">literal</mark>',
    "<mark data-color='yellow'>literal</mark>",
    '<mark>literal</mark>',
    '<U>literal</U>',
    '<mark data-color=" yellow">literal</mark>',
    '<script>alert(1)</script>',
    '<img src=x onerror=alert(1)>',
    'unopened</u>',
    'unopened</mark>',
  ]
  for (const source of exactPreserved) {
    const document = parseMarkdown(source)
    assert.equal(allMarks(document).length, 0, source)
    assert.equal(document.textContent, source, source)
    assert.equal(serializeMarkdown(document), source, source)
    assert.equal(roundTrip(source), source, source)
  }

  for (const source of ['<u>unclosed', '<mark data-color="green">unclosed']) {
    const document = parseMarkdown(source)
    assert.equal(allMarks(document).length, 0, source)
    assert.equal(document.textContent, source, source)
    const output = roundTrip(source)
    assert.equal(parseMarkdown(output).textContent, source, source)
    assert.equal(allMarks(parseMarkdown(output)).length, 0, source)
  }

  const crossedSource = '<u><mark data-color="yellow">x</u></mark>'
  const crossed = parseMarkdown(crossedSource)
  assert.equal(allMarks(crossed).some(item => item.name === 'underline'), false)
  assert.equal(crossed.textContent, '<u>x</u>')
  assert.equal(roundTrip(crossedSource), String.raw`\<u><mark data-color="yellow">x</u></mark>`)
})

test('highlight schema exposes validated data attributes and distinct DOM classes', () => {
  const highlight = markdownSchema.marks.highlight
  for (const tone of HIGHLIGHT_TONES) {
    const dom = highlight.spec.toDOM(highlight.create({ tone }))
    assert.equal(dom[0], 'mark')
    assert.equal(dom[1]['data-highlight'], tone)
    assert.equal(dom[1].class, `md-highlight md-highlight-${tone}`)
  }
  const fallback = highlight.spec.toDOM(highlight.create({ tone: 'cyan' }))
  assert.equal(fallback[1]['data-highlight'], 'yellow')
  assert.equal(fallback[1].class, 'md-highlight md-highlight-yellow')
  const rule = highlight.spec.parseDOM[0]
  assert.equal(rule.getAttrs({ getAttribute: () => 'purple' }).tone, 'purple')
  assert.equal(rule.getAttrs({ getAttribute: () => 'cyan' }).tone, 'yellow')
  assert.equal(rule.getAttrs({ getAttribute: () => null }).tone, 'yellow')
  assert.equal(normalizeHighlightTone(' BLUE '), 'blue')
  assert.equal(normalizeHighlightTone('unknown'), 'yellow')
  assert.deepEqual(markdownSchema.marks.underline.spec.toDOM(markdownSchema.marks.underline.create()), ['u', 0])

  const invalidDoc = markdownSchema.nodes.doc.create(null, markdownSchema.nodes.paragraph.create(null, markdownSchema.text('文字', [highlight.create({ tone: 'cyan' })])))
  assert.equal(serializeMarkdown(invalidDoc), '<mark data-color="yellow">文字</mark>')
  assert.equal(allMarks(parseMarkdown('==文字=='))[0].attrs.tone, 'yellow')
})
