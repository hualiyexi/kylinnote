import type { Task } from './api.ts'
import { calendarDays, taskDay } from './views.ts'

// The calendar uses the store's “all” filter, which also includes notes.
export function monthTasks(month: string, visible: Task[]) {
  const days = new Map<string, Task[]>(calendarDays(month).map(day => [day, []]))
  for (const task of visible) {
    if (task.kind !== 'note') days.get(taskDay(task))?.push(task)
  }
  return days
}
