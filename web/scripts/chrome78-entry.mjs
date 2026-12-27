// Production HTML entry for Chrome 78 builds. Polyfills execute before the app
// module body (ES module evaluation order is depth-first in import order).
import './chrome78-polyfills.mjs'
import '../src/main.ts'
