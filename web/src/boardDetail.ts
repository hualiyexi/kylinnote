type CardBox = Pick<DOMRectReadOnly, 'left' | 'right' | 'top'>

export function boardDetailRect(viewWidth: number, viewHeight: number, card?: CardBox) {
  const margin = 12
  const narrow = viewWidth <= 680
  const width = Math.min(narrow ? 480 : 400, viewWidth - margin * 2)
  const height = Math.min(narrow ? 560 : 328, viewHeight - margin * 2)
  const maxLeft = viewWidth - margin - width
  const maxTop = viewHeight - margin - height
  const clamp = (value: number, max: number) => Math.max(margin, Math.min(value, max))
  let left = (viewWidth - width) / 2
  let top = (viewHeight - height) / 2
  if (card && !narrow) {
    const right = card.right + margin
    const before = card.left - margin - width
    left = right <= maxLeft || (before < margin && viewWidth - card.right >= card.left) ? right : before
    top = card.top
  }
  return { left: clamp(left, maxLeft), top: clamp(top, maxTop), width, height, narrow }
}
