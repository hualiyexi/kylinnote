import type { Attachment } from './api.ts'
import type { IconName } from './icons.ts'

export type AttachmentKind = 'text' | 'document' | 'pdf' | 'image' | 'audio' | 'video' | 'archive' | 'unknown'

export type AttachmentIconInput = Pick<Attachment, 'mime' | 'isImage' | 'originalName'>

export const attachmentIconMap: Record<AttachmentKind, IconName> = {
  text: 'attachmentText',
  document: 'attachmentDocument',
  pdf: 'attachmentPdf',
  image: 'attachmentImage',
  audio: 'attachmentAudio',
  video: 'attachmentVideo',
  archive: 'attachmentArchive',
  unknown: 'attachmentUnknown',
}

const PDF_MIME = new Set(['application/pdf', 'application/x-pdf'])
const TEXT_MIME = new Set(['text/plain', 'text/markdown', 'text/x-markdown', 'application/x-markdown'])
const DOCUMENT_MIME = new Set([
  'application/rtf', 'application/x-rtf', 'text/rtf',
  'application/msword', 'application/vnd.ms-excel', 'application/vnd.ms-powerpoint',
  'application/vnd.apple.pages', 'application/vnd.apple.numbers', 'application/vnd.apple.keynote',
  'application/epub+zip', 'application/json', 'application/xml',
])
const ARCHIVE_MIME = new Set([
  'application/zip', 'application/x-zip-compressed', 'application/x-zip',
  'application/gzip', 'application/x-gzip', 'application/x-7z-compressed',
  'application/vnd.rar', 'application/x-rar-compressed', 'application/x-rar',
  'application/x-tar', 'application/x-bzip', 'application/x-bzip2', 'application/x-xz',
  'application/zstd', 'application/x-zstd', 'application/x-compressed', 'application/x-compress',
  'application/x-lzma', 'application/x-lzip', 'application/x-archive',
  'application/java-archive', 'application/vnd.android.package-archive',
])

const IMAGE_EXTENSIONS = new Set([
  'png', 'jpg', 'jpeg', 'jpe', 'jfif', 'gif', 'webp', 'bmp', 'dib', 'svg', 'svgz', 'ico',
  'tif', 'tiff', 'heic', 'heif', 'avif', 'apng', 'psd', 'jxl',
])
const AUDIO_EXTENSIONS = new Set([
  'mp3', 'mp2', 'mpga', 'wav', 'wave', 'flac', 'aac', 'm4a', 'm4b', 'ogg', 'oga', 'opus',
  'wma', 'aiff', 'aif', 'aifc', 'mid', 'midi', 'amr', 'ac3', 'ape', 'mka', 'caf',
])
const VIDEO_EXTENSIONS = new Set([
  'mp4', 'm4v', 'mov', 'qt', 'webm', 'mkv', 'avi', 'wmv', 'flv', 'f4v', 'mpg', 'mpeg', 'mpe',
  'm2v', '3gp', '3g2', 'ogv', 'vob', 'mts', 'm2ts', 'asf', 'rm', 'rmvb',
])
const ARCHIVE_EXTENSIONS = new Set([
  'zip', '7z', 'rar', 'gz', 'gzip', 'tgz', 'tar', 'bz', 'bz2', 'tbz', 'tbz2', 'xz', 'txz',
  'zst', 'zstd', 'lz', 'lz4', 'lzma', 'cab', 'arj', 'ace', 'jar', 'war', 'ear', 'apk', 'iso',
  'deb', 'rpm',
])
const TEXT_EXTENSIONS = new Set([
  'txt', 'text', 'md', 'markdown', 'mdown', 'mkd', 'mdx', 'log', 'ini',
])
const DOCUMENT_EXTENSIONS = new Set([
  'doc', 'docx', 'docm', 'dot', 'dotx', 'dotm',
  'xls', 'xlsx', 'xlsm', 'xlsb', 'xlt', 'xltx', 'xltm', 'xlam',
  'ppt', 'pptx', 'pptm', 'pot', 'potx', 'potm', 'pps', 'ppsx', 'ppsm', 'ppam',
  'odt', 'ods', 'odp', 'odg', 'rtf', 'csv', 'tsv', 'json', 'xml', 'html', 'htm', 'xhtml',
  'yaml', 'yml', 'pages', 'numbers', 'key', 'wps', 'et', 'dps', 'epub',
])
// OOXML/OpenDocument files are zip containers, but their type is a document.
const OFFICE_EXTENSIONS = new Set([
  'doc', 'docx', 'docm', 'dot', 'dotx', 'dotm',
  'xls', 'xlsx', 'xlsm', 'xlsb', 'xlt', 'xltx', 'xltm', 'xlam',
  'ppt', 'pptx', 'pptm', 'pot', 'potx', 'potm', 'pps', 'ppsx', 'ppsm', 'ppam',
  'odt', 'ods', 'odp', 'odg', 'pages', 'numbers', 'key', 'wps', 'et', 'dps',
])

function normalizeMime(mime: string) {
  return typeof mime === 'string' ? mime.split(';')[0].trim().toLowerCase() : ''
}

function extensionOf(originalName: string) {
  if (typeof originalName !== 'string') return ''
  const base = originalName.trim().split(/[\\/]/).pop() || ''
  const dot = base.lastIndexOf('.')
  return dot > 0 && dot < base.length - 1 ? base.slice(dot + 1).toLowerCase() : ''
}

function isOfficeMime(mime: string) {
  return mime.includes('officedocument') || mime.includes('opendocument')
    || mime.includes('wordprocessingml') || mime.includes('spreadsheetml') || mime.includes('presentationml')
    || mime.includes('ms-word') || mime.includes('ms-excel') || mime.includes('ms-powerpoint')
    || mime.includes('msword') || mime.includes('ms-office')
}

function mimeKind(mime: string): AttachmentKind | undefined {
  if (!mime) return undefined
  if (PDF_MIME.has(mime)) return 'pdf'
  if (mime.startsWith('image/')) return 'image'
  if (mime.startsWith('audio/')) return 'audio'
  if (mime.startsWith('video/')) return 'video'
  if (TEXT_MIME.has(mime)) return 'text'
  if (DOCUMENT_MIME.has(mime) || isOfficeMime(mime) || mime.endsWith('+json') || mime.endsWith('+xml')) {
    return 'document'
  }
  if (ARCHIVE_MIME.has(mime)) return 'archive'
  if (mime.startsWith('text/')) return 'document'
  return undefined
}

function extensionKind(extension: string): AttachmentKind | undefined {
  if (!extension) return undefined
  if (IMAGE_EXTENSIONS.has(extension)) return 'image'
  if (extension === 'pdf') return 'pdf'
  if (AUDIO_EXTENSIONS.has(extension)) return 'audio'
  if (VIDEO_EXTENSIONS.has(extension)) return 'video'
  if (ARCHIVE_EXTENSIONS.has(extension)) return 'archive'
  if (TEXT_EXTENSIONS.has(extension)) return 'text'
  if (DOCUMENT_EXTENSIONS.has(extension)) return 'document'
  return undefined
}

export function attachmentKind(attachment: AttachmentIconInput): AttachmentKind {
  const mime = normalizeMime(attachment.mime)
  const extension = extensionOf(attachment.originalName)
  if (attachment.isImage === true || mime.startsWith('image/')) return 'image'
  const fromMime = mimeKind(mime)
  if (fromMime === 'archive' && OFFICE_EXTENSIONS.has(extension)) return 'document'
  if (fromMime) return fromMime
  return extensionKind(extension) || 'unknown'
}

export function attachmentIcon(attachment: AttachmentIconInput): IconName {
  return attachmentIconMap[attachmentKind(attachment)]
}
