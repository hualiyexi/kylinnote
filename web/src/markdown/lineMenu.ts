import type { IconName } from '../icons.ts'
import type { MarkdownCommandName } from './commands.ts'

export type LineMenuActionName = 'attachment' | 'subtask' | 'tag'
export type LineMenuIcon = IconName | 'separator'

export interface LineMenuItem {
  id: string
  label: string
  icon: LineMenuIcon
  command?: MarkdownCommandName
  action?: LineMenuActionName
}

export interface LineMenuGroup {
  id: string
  label: string
  items: LineMenuItem[]
}

export const LINE_MENU_GROUPS: ReadonlyArray<LineMenuGroup> = [
  {
    id: 'text',
    label: '文本样式',
    items: [
      { id: 'paragraph', label: '正文', icon: 'format', command: 'paragraph' },
      { id: 'heading1', label: '一级标题', icon: 'heading1', command: 'heading1' },
      { id: 'heading2', label: '二级标题', icon: 'heading2', command: 'heading2' },
      { id: 'heading3', label: '三级标题', icon: 'heading3', command: 'heading3' },
    ],
  },
  {
    id: 'lists',
    label: '列表',
    items: [
      { id: 'bullets', label: '无序列表', icon: 'bullets', command: 'bullets' },
      { id: 'numbers', label: '有序列表', icon: 'numbers', command: 'numbers' },
      { id: 'checklist', label: '检查项', icon: 'editorChecklist', command: 'checklist' },
    ],
  },
  {
    id: 'blocks',
    label: '块',
    items: [
      { id: 'quote', label: '引用', icon: 'quote', command: 'quote' },
      { id: 'divider', label: '分割线', icon: 'separator', command: 'divider' },
    ],
  },
  {
    id: 'actions',
    label: '插入',
    items: [
      { id: 'attachment', label: '附件', icon: 'editorAttachment', action: 'attachment' },
      { id: 'subtask', label: '子任务', icon: 'subtask', action: 'subtask' },
      { id: 'tag', label: '标签', icon: 'tag', action: 'tag' },
    ],
  },
]

export interface LineMenuCapabilities {
  attachment?: boolean
  subtask?: boolean
  tag?: boolean
}

export function visibleLineMenuGroups(capabilities: LineMenuCapabilities = {}): LineMenuGroup[] {
  return LINE_MENU_GROUPS.map(group => ({
    ...group,
    items: group.items.filter(item => {
      if (item.action === 'attachment') return !!capabilities.attachment
      if (item.action === 'subtask') return !!capabilities.subtask
      if (item.action === 'tag') return !!capabilities.tag
      return true
    }),
  })).filter(group => group.items.length > 0)
}
