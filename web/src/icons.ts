// Match the measured web controls first, then AppIcons.cpp for native-only actions.
export const icons = {
  tasks: 'list-sidebar', month: 'calendar-sidebar', railSearch: 'search-sidebar', search: 'search',
  grid: 'all-list', list: 'normal-list', folder: 'folder', noteList: 'note-list', inbox: 'inbox-list',
  calendar: 'calendar-schedule', tomorrow: 'tomorrow-list', week: 'today-icon-su',
  desktop: 'mobile-edit', note: 'note', star: 'pin-task', pinned: 'pin-task-section', unpin: 'unpin-task',
  flag: 'priority-0', bell: 'item-reminder', done: 'sidebar-completed-list', abandoned: 'wont-do',
  check: 'selected', checkbox: 'checkbox', hoverCheck: 'hover-checkbox', completed: 'completed',
  checklist: 'md-item-checked', trash: 'delete', archive: 'archive', archived: 'closed-list',
  unarchive: 'unarchive', restore: 'restore', undo: 'undo', refresh: 'sidebar-sync', panel: 'sidebar-collapse', expandPanel: 'sidebar-expand',
  info: 'note-info', tag: 'tag', clock: 'timecard_time', repeat: 'item-repeat', format: 'md-tl-text',
  attachment: 'attachment',
  // Attachment type icons use existing native glyphs from IconData.gen.cpp.
  attachmentText: 'text', attachmentDocument: 'document', attachmentPdf: 'pdf',
  attachmentImage: 'image_gallary', attachmentAudio: 'audio', attachmentVideo: 'video',
  attachmentArchive: 'zip', attachmentUnknown: 'attachment',
  plus: 'add', quickAdd: 'add-kanban-task', close: 'close', right: 'chevron-right', down: 'thin-triangle-down',
  lastMonth: 'last-month', nextMonth: 'next-month',
  // Month navigator arrows are the original kalendae pair; lastMonth/nextMonth keep their own glyphs.
  chevronLeft: 'kalendae-chevron-left', chevronRight: 'kalendae-chevron-right',
  // Date shortcuts and the statutory holiday badges (休 / 班).
  quickToday: 'quick-today', quickTomorrow: 'quick-tomorrow', quickNextWeek: 'quick-nextweek',
  quickNextMonth: 'quick-nextmonth', quickClear: 'quick-clear',
  calendarHoliday: 'calendar-holiday', calendarWorkday: 'calendar-workday',
  // Task context menu.
  addSubtask: 'subtask-bold', linkParent: 'bind-parent', moveTo: 'move-list', copy: 'copy',
  link: 'md-tl-link', convertTask: 'convert-task', convertNote: 'convert_note',
  more: 'more', titleMore: 'more-titlebar', enter: 'send', subtask: 'subtask-bold', edit: 'edit',
  settings: 'setting',
  viewList: 'list-mode', viewBoard: 'kanban-mode',
  text: 'item-text', sort: 'sort', hideDone: 'hide-completed', hideDetails: 'hide-details',
  defaultOrder: 'sort-by-default', dateOrder: 'sort-by-duedate', priorityOrder: 'sort-by-priority',
  createdOrder: 'sort-by-create-time', titleOrder: 'sort-by-title',
  heading: 'md-tl-heading', bold: 'md-tl-bold', italic: 'md-tl-italic', strike: 'md-tl-strikethrough',
  underline: 'md-tl-underline', highlight: 'v1_markdown_highlight_block_pen_line',
  expandEditor: 'md-tl-fullscreen', shrinkEditor: 'md-tl-fullscreen-exit', insertDate: 'md-tl-date',
  editorAttachment: 'md-tl-attachment', editorChecklist: 'md-tl-list-3',
  heading1: 'md-tl-h1', heading2: 'md-tl-h2', heading3: 'md-tl-h3',
  heading4: 'md-tl-h4', heading5: 'md-tl-h5', heading6: 'md-tl-h6',
  bullets: 'md-tl-list-1', numbers: 'md-tl-list-2', quote: 'md-tl-quote', code: 'md-tl-code-inline',
} as const

export type IconName = keyof typeof icons
export const weekdays = ['su', 'mo', 'tu', 'we', 'th', 'fr', 'sa']
export const iconIds = new Set([
  ...Object.values(icons), ...[1, 2, 3].map(n => `priority-${n}`),
  ...weekdays.map(day => `today-icon-${day}`),
  ...Array.from({ length: 31 }, (_, i) => `today-icon-${i + 1}`),
])
