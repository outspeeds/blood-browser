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
- **Waiting:** redraw for typing and hover (None from `Page.changed`). Idea: run the painting without pixels, hash the
  commands per 256 rows from the top of the page, repaint the bands that differ. First the scroll job's split of the
  25 ms redraw on GitHub's page into style and layout check, and painting.
- **Next:** the top of the new profile for the text page. Ideas: a cheaper scene key than a hash of every box, drawing
  in bands on several threads, inset shadows, a scene that is updated instead of rebuilt.
