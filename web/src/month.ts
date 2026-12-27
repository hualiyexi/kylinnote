import type { Task } from './api.ts'
import { calendarDays, shiftDay, taskDay } from './views.ts'

// The calendar consumes an activity snapshot rather than the current list/search scope.
export function monthTasks(month: string, visible: Task[]) {
  const days = new Map<string, Task[]>(calendarDays(month).map(day => [day, []]))
  for (const task of visible) {
    if (task.kind !== 'note') days.get(taskDay(task))?.push(task)
  }
  return days
}

export function scheduleForDay(task: Task, day: string) {
  const start = task.startAtUtcMs
  const due = task.dueAtUtcMs
  if (start == null && due == null) {
    const source = taskDay(task)
    const days = Math.round((Date.parse(day) - Date.parse(source)) / 86400000)
    return {
      allDayDate: day, startAtUtcMs: null, dueAtUtcMs: null,
      ...(task.allDayEndDate !== undefined
        ? { allDayEndDate: task.allDayEndDate ? shiftDay(task.allDayEndDate, days) : null }
        : {}),
    }
  }
  const source = taskDay(task)
  const delta = Math.round((Date.parse(day) - Date.parse(source)) / 86400000) * 86400000
  return {
    allDayDate: null,
    startAtUtcMs: start == null ? null : start + delta,
    dueAtUtcMs: due == null ? null : due + delta,
    ...(task.allDayEndDate !== undefined ? { allDayEndDate: null } : {}),
  }
}
