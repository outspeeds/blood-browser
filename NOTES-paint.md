# Drawing speed: where the work stands

Branch `work/paint`, started from 67d6e95. Goal: much faster drawing without changing a pixel.

- **Done and measured (5cae5f4):** shadows, 85.6 to 15.4 ms on the shadow page. Pictures identical.
- **Being checked (7dc3044, merged in 394dd9e):** letters in blocks, image rows, halving, underline gaps, glyph lookup,
  the last picture's memory used again, links checked only when the scene is rebuilt.
  Measured at 7dc3044: text 1.39 to 0.59 ms, images 24.9 to 8.2, shadows 83.3 to 14.7. Pictures identical.
- **How it's measured:** the "Paint bench" workflow builds old and new code, compares 1545 pages and three timed ones
  byte for byte, prints medians and a profile. It skips on `[check only]`.
- **Windows, before:** Wikipedia scroll and redraw 3.4 to 3.67 ms (the "try" job of branches with the old code).
- **Files outside pkg/paint and pkg/raster:** two `paint_cache.reuse` lines and `net.lower` in pkg/pagehost/main.blood,
  `.desktop-tests`, tests/paint, paint-bench.yml.
- **Blood's limit:** no new fields in anything `web.Page` holds (`paint.Cache`, `Glyphs`, `raster.Canvas`), or the check
  refuses `cv_draw_ink`, `screenshot_clip` and `WindowSeed.close`. Keep state in `Painter` or in a map that exists.
- **Tried and dropped:** building the whole browser twice to time real pages. The compiler failed after 44 minutes.
- **Merged:** ab838b5, as 856b0a7 on work/next. Wikipedia on Windows 2.81 ms a scroll, before 3.4 to 3.67.
- **cf73afc, in ready6:** the scene is kept on pages that only declare a transition and while fixed or sticky boxes move;
  `Page.changed` says where animations changed the page; positioned boxes move along with a `preserve-3d` element.
  Comparison run 53168884402: pictures identical, scrolling a page with a sticky header 2.2 to 1.2 ms. Run 53168884381:
  208 paint and 68 raster tests pass, the Windows build compiles, `try` failed on the 3 s limit for local pages.
- **NOT COMPILED, NOT TESTED:** `clip-path` shapes on SVG elements (shape.blood, svg.blood, two tests in
  resource_tests.blood). GitHub Actions is blocked. A group's default box leaves out the strokes in it.
- **Still to look at:** DuckDuckGo's side menu, the Rust logo and Google's sign-in button on the real pages.
- **Next:** the profile for the text page again. Ideas: a cheaper scene key than a hash of every box, drawing in bands
  on several threads, a scene that is updated instead of rebuilt.

## work/paint-2, from 06b60529

Each commit stands alone. `[uncompiled]` means what it says; GitHub Actions is blocked.

- **Redraw only what changed when typing or hovering:** `paint.watch_rows` (pkg/paint/watch.blood) records the commands of
  the view, as for a PDF, and makes a number for each band of rows. Equal numbers mean equal pictures; the tests compare
  with real pictures. `Page.row_numbers` (pkg/engine/web/rows.blood) is the call for the window. The scroll job wires it
  into `Easel.update`. Pages with frames give no numbers yet.
- **SVG clip-path:** pictures are cut around their own place, text isn't cut. Known limit: a group's default box leaves
  out its strokes.
- **Graphics card:** docs/GPU.md, a design only.

### MotionMark 1.3.1

Read from the tests' own sources. Nothing that they call is missing in the engine, by name; none was run here.

| Test | What it asks per frame | Where our time should go |
| --- | --- | --- |
| Multiply | `div`s with one or two 100% corners, `rotate()`, `hsla()` background, `display` | styles of each element, then one path each |
| Canvas Arcs | `arc` stroked or filled, one by one | outline of the stroke, edges per row |
| Leaves | `img` with `translate() rotate()` and `opacity` | styles, a layer and a turned picture each |
| Paths | one long path of lines and curves, stroked in pieces | sorting crossings in each row |
| Canvas Lines | short lines with square ends, four discs filled with a gradient | outline and edges; gradient rows |
| Images | 50 x 50 canvases: `getImageData`, change, `putImageData` | script, and a copy of every canvas per picture |
| Design | copies of a table, new `color` and `translate()` each | styles, letters of 52 px |
| Suits | SVG paths and `rect`s with `clip-path`, each with its own gradient, new `transform` | finding `url(#id)`, clip masks |

- **Fixed [uncompiled]:** every `url(#id)` walked the document from its start, so Suits cost the square of its shapes.
  It uses the document's index now.
- **Fixed [uncompiled]:** `clearRect` on the whole canvas blended each pixel. It writes them now.
- **To do, pkg/engine:** `cv_prepare` copies the pixels of every canvas for every picture, changed or not: 5 MB a frame
  at 1600 x 800, kept twice. Lend them to the painter instead, or copy only canvases drawn on since.
- **Changed [uncompiled]:** a canvas's picture keeps its memory from frame to frame. It is still copied.
- **To do, pkg/paint:** each SVG shape turns about 25 style values into text and parses them again (`svg_property`).
- **Local checks:** on this PC `blood check pkg/paint` needs 1 GB (peak) and didn't end in three minutes; the tests of
  pkg/raster needed 0.5 GB and didn't either. No result, good or bad, for anything on this branch.
- **First thing when builds work:** `blood test pkg/raster pkg/paint`, above all watch_tests.blood, then `--motion`
  before and after.
- **Timing:** `raster.probe --motion` draws each kind alone and prints a sum of the picture.
