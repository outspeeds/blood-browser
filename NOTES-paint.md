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
- **Being checked:** the scene is kept on pages that only declare a transition (`styles.motion`), and `Page.changed`
  (pkg/engine/web/changed.blood) says where running animations can have changed the page. The scroll job wires it into
  its easel, on origin/work/scroll 1384159, when I send it a checked commit.
- **Found:** fixed and sticky boxes move in the tree on every scroll, so the scene is rebuilt then. Next to fix.
- **After the redrawing of unchanged parts:** DuckDuckGo's side menu (button at the top right of the results) has no
  background, so its text lies over the results. Seen on eaa4eb8 with the old drawing code. First see whether work/next
  7c54145 still does it. If it is styles or stacking, it goes to the layout job.
- **Next:** the top of the new profile for the text page. Ideas: a cheaper scene key than a hash of every box, drawing
  in bands on several threads, inset shadows, a scene that is updated instead of rebuilt.
