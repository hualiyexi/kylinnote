import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { attachmentIcon, attachmentIconMap, attachmentKind } from '../src/attachmentIcons.ts'
import { iconIds, icons } from '../src/icons.ts'

const input = (originalName, mime = '', isImage = false) => ({ originalName, mime, isImage })

function expectKind(originalName, mime, isImage, kind) {
  const attachment = input(originalName, mime, isImage)
  const label = `${JSON.stringify(originalName)} mime=${JSON.stringify(mime)} isImage=${isImage}`
  assert.equal(attachmentKind(attachment), kind, `${label} kind`)
  assert.equal(attachmentIcon(attachment), attachmentIconMap[kind], `${label} icon`)
}

test('attachment icons reuse native glyphs and are registered in iconIds automatically', () => {
  const expectedIcons = {
    attachmentText: 'text',
    attachmentDocument: 'document',
    attachmentPdf: 'pdf',
    attachmentImage: 'image_gallary',
    attachmentAudio: 'audio',
    attachmentVideo: 'video',
    attachmentArchive: 'zip',
    attachmentUnknown: 'attachment',
  }
  for (const [semantic, glyph] of Object.entries(expectedIcons)) {
    assert.equal(icons[semantic], glyph, semantic)
    assert.ok(iconIds.has(glyph), `iconIds must include ${glyph}`)
  }
  assert.deepEqual(attachmentIconMap, {
    text: 'attachmentText',
    document: 'attachmentDocument',
    pdf: 'attachmentPdf',
    image: 'attachmentImage',
    audio: 'attachmentAudio',
    video: 'attachmentVideo',
    archive: 'attachmentArchive',
    unknown: 'attachmentUnknown',
  })

  // Existing semantic mappings are unchanged.
  assert.equal(icons.text, 'item-text')
  assert.equal(icons.attachment, 'attachment')
  assert.equal(icons.archive, 'archive')

  const source = readFileSync(fileURLToPath(new URL('../../src/ui/icons/IconData.gen.cpp', import.meta.url)), 'utf8')
  for (const glyph of new Set(Object.values(expectedIcons))) {
    assert.ok(source.includes(`    {"${glyph}",`), `IconData.gen.cpp must define ${glyph}`)
  }
})

test('PDF uses MIME first and falls back to the extension for generic MIME', () => {
  expectKind('notes.txt', 'application/pdf', false, 'pdf')
  expectKind('report.pdf', 'application/octet-stream', false, 'pdf')
  expectKind('report.pdf', '', false, 'pdf')
  expectKind('REPORT.PDF', '', false, 'pdf')
  expectKind('scan.bin', ' Application/PDF ; charset=binary ', false, 'pdf')
  expectKind('scan.pdf', 'application/x-pdf', false, 'pdf')
})

test('images prefer isImage and image MIME over extensions', () => {
  expectKind('photo.bin', 'application/octet-stream', true, 'image')
  expectKind('document.pdf', 'application/pdf', true, 'image')
  expectKind('photo.txt', 'image/png', false, 'image')
  expectKind('photo.bin', 'IMAGE/PNG; charset=binary', false, 'image')
  expectKind('Photo.JPG', '', false, 'image')
  expectKind('icon.svg', 'application/octet-stream', false, 'image')
  expectKind('pic.webp', '', false, 'image')
  expectKind('scan.tiff', '', false, 'image')
})

test('text/plain and markdown map to the text glyph', () => {
  expectKind('notes.unknown', 'text/plain', false, 'text')
  expectKind('README.md', 'application/octet-stream', false, 'text')
  expectKind('CHANGELOG.MD', '', false, 'text')
  expectKind('notes.txt', 'Text/Plain; charset=utf-8', false, 'text')
  expectKind('outline.markdown', '', false, 'text')
  expectKind('draft.mdx', '', false, 'text')
  expectKind('service.log', 'application/octet-stream', false, 'text')
  expectKind('settings.ini', 'application/octet-stream', false, 'text')
})

test('Office and general documents map to the document glyph, never zip', () => {
  expectKind('report.docx', 'application/vnd.openxmlformats-officedocument.wordprocessingml.document', false, 'document')
  expectKind('REPORT.DOCX', 'application/octet-stream', false, 'document')
  expectKind('budget.xlsx', '', false, 'document')
  expectKind('slides.PPTX', 'application/octet-stream', false, 'document')
  expectKind('memo.doc', 'application/msword', false, 'document')
  expectKind('sheet.xls', 'application/vnd.ms-excel', false, 'document')
  expectKind('deck.ppt', 'application/vnd.ms-powerpoint', false, 'document')
  expectKind('plan.odt', 'application/vnd.oasis.opendocument.text', false, 'document')
  expectKind('table.ods', 'application/vnd.oasis.opendocument.spreadsheet', false, 'document')
  expectKind('slides.odp', 'application/vnd.oasis.opendocument.presentation', false, 'document')
  expectKind('memo.rtf', 'application/rtf', false, 'document')
  expectKind('data.csv', 'text/csv', false, 'document')
  expectKind('data.csv', 'application/octet-stream', false, 'document')
  expectKind('page.html', 'text/html', false, 'document')
  expectKind('feed.json', 'application/json', false, 'document')
  expectKind('config.yaml', 'application/octet-stream', false, 'document')
})

test('Office OOXML and OpenDocument extensions override zip MIME', () => {
  expectKind('report.docx', 'application/zip', false, 'document')
  expectKind('REPORT.DOCX', 'application/x-zip-compressed', false, 'document')
  expectKind('budget.xlsx', 'application/zip', false, 'document')
  expectKind('slides.pptx', 'application/zip', false, 'document')
  expectKind('plan.odt', 'application/zip', false, 'document')
  expectKind('memo.doc', 'application/x-zip-compressed', false, 'document')
  expectKind('report.zip.docx', 'application/zip', false, 'document')
  // A real archive remains an archive.
  expectKind('archive.zip', 'application/zip', false, 'archive')
  expectKind('archive.DOCX.ZIP', 'application/zip', false, 'archive')
  expectKind('report.docx.zip', '', false, 'archive')
})

test('archives cover zip, 7z, rar, gzip and other compressed formats', () => {
  expectKind('photos.zip', 'application/zip', false, 'archive')
  expectKind('photos.zip', 'application/octet-stream', false, 'archive')
  expectKind('photos.ZIP', '', false, 'archive')
  expectKind('bundle.7z', '', false, 'archive')
  expectKind('bundle.7z', 'application/x-7z-compressed', false, 'archive')
  expectKind('bundle.rar', 'application/vnd.rar', false, 'archive')
  expectKind('bundle.tar.gz', '', false, 'archive')
  expectKind('bundle.tgz', 'application/gzip', false, 'archive')
  expectKind('bundle.gz', 'application/octet-stream', false, 'archive')
  expectKind('bundle.bz2', '', false, 'archive')
  expectKind('bundle.xz', '', false, 'archive')
  expectKind('bundle.zst', '', false, 'archive')
  expectKind('bundle.tar', 'application/x-tar', false, 'archive')
})

test('audio and video use media MIME first and extension fallback', () => {
  expectKind('song.mp3', 'audio/mpeg', false, 'audio')
  expectKind('song.bin', 'audio/mpeg', false, 'audio')
  expectKind('song.BIN', 'Audio/MPEG; charset=binary', false, 'audio')
  expectKind('song.flac', 'application/octet-stream', false, 'audio')
  expectKind('voice.m4a', '', false, 'audio')
  expectKind('voice.wav', '', false, 'audio')
  expectKind('voice.ogg', '', false, 'audio')
  expectKind('voice.opus', '', false, 'audio')

  expectKind('clip.mp4', 'video/mp4', false, 'video')
  expectKind('clip.bin', 'video/mp4', false, 'video')
  expectKind('clip.MOV', 'application/octet-stream', false, 'video')
  expectKind('clip.webm', '', false, 'video')
  expectKind('clip.mkv', '', false, 'video')
  expectKind('clip.3gp', '', false, 'video')
  expectKind('clip.bin', 'Video/MP4; codecs=avc1', false, 'video')
})

test('specific MIME wins over a conflicting extension, generic MIME defers to extension', () => {
  expectKind('report.pdf', 'text/plain', false, 'text')
  expectKind('photo.png', 'application/pdf', false, 'pdf')
  expectKind('photo.png', 'image/png', false, 'image')
  expectKind('report.pdf', 'image/png', false, 'image')
  expectKind('clip.mp3', 'video/mp4', false, 'video')
  expectKind('song.mp4', 'audio/mpeg', false, 'audio')
  expectKind('notes.txt', 'application/vnd.openxmlformats-officedocument.wordprocessingml.document', false, 'document')
  expectKind('archive.zip', 'application/pdf', false, 'pdf')

  for (const generic of ['', '   ', 'application/octet-stream', 'binary/octet-stream', 'application/x-custom']) {
    expectKind('report.pdf', generic, false, 'pdf')
    expectKind('report.docx', generic, false, 'document')
    expectKind('archive.zip', generic, false, 'archive')
    expectKind('song.mp3', generic, false, 'audio')
    expectKind('clip.mp4', generic, false, 'video')
    expectKind('photo.png', generic, false, 'image')
  }
})

test('case, MIME parameters, multiple dots and path separators are handled', () => {
  expectKind('REPORT.DOCX', 'application/octet-stream', false, 'document')
  expectKind('Photo.JPEG', '', false, 'image')
  expectKind('Track.FLAC', '', false, 'audio')
  expectKind('Movie.WEBM', '', false, 'video')
  expectKind('BACKUP.TAR.GZ', '', false, 'archive')
  expectKind('README.Markdown', '', false, 'text')
  expectKind('scan.PdF', ' Application/PDF ; charset=binary ', false, 'pdf')
  expectKind('C:\\Users\\demo\\REPORT.DOCX', 'application/octet-stream', false, 'document')
  expectKind('/tmp/archive.ZIP', '', false, 'archive')
})

test('unknown files fall back to the attachment glyph', () => {
  expectKind('', '', false, 'unknown')
  expectKind('README', '', false, 'unknown')
  expectKind('mystery.bin', 'application/octet-stream', false, 'unknown')
  expectKind('payload.foo', 'application/x-foo', false, 'unknown')
  expectKind('setup.exe', 'application/x-msdownload', false, 'unknown')
  expectKind('.gitignore', '', false, 'unknown')
  expectKind('trailing.', 'application/octet-stream', false, 'unknown')
  expectKind('report.pdf.bak', 'application/octet-stream', false, 'unknown')
  expectKind('archive.zip.exe', '', false, 'unknown')
  assert.equal(attachmentIcon(input('mystery.bin', 'application/octet-stream')), 'attachmentUnknown')
  assert.equal(icons.attachmentUnknown, 'attachment')
})
