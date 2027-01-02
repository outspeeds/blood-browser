# Drawing pages on the graphics card

A design, not code yet. Numbers marked *estimate* are calculated or assumed; the others were measured.

## What it's for

Ordinary pages are already drawn quickly on the processor: one scroll step of a large Wikipedia article takes 2.8 ms on
Windows, a page of text 0.6 ms on the Linux test machine. The card won't make those feel different. It helps where many
pixels change in every frame:

| Case | Today | With the card (*estimate*) |
| --- | --- | --- |
| Moving or fading a layer that is already drawn | its area is drawn again each frame | under 0.5 ms, nothing is drawn again |
| Blurred shadows and backdrops | 15 ms for a page full of shadows | 1 to 2 ms |
| Scaled images | 8 ms for a page full of images | under 1 ms after the upload |
| 4K screens | four times the cost of 1080p | nearly the cost of 1080p |
| MotionMark's Leaves, Multiply and Suits | limited by pixels | limited by styles and scripts |
| Text and boxes | 0.6 to 3 ms | 0.5 to 2 ms |

The estimates have to be checked with a prototype of step 1 before anything else is built.

## Who draws

Pages stay locked up. They get no graphics driver, which is a large and often attacked piece of code. The page process
sends a list of commands, and the window draws them: it has a Direct3D 12 device for its own surface already. A driver
that fails then takes down the device, not the page.

The list is what `Device` in `pkg/paint/display.blood` receives today: save, restore, transform, clip, rectangle, path,
stroke, shadow, layer, text, picture. Printing to PDF already records it as `Draw`. For the card it is written to shared
memory in a flat form without pointers. The window treats it as hostile: counts, indices, sizes and nesting are checked
before use, and a limit on work per frame keeps one page from stopping the others.

## How each thing is drawn

- **Rectangles, rounded boxes, borders and box shadows:** one instanced quad each, with the edge worked out in the
  shader. A box shadow has a formula, so no blur is needed.
- **Text:** the processor still makes each glyph's mask, so letters stay as they are. The masks go into one shared
  texture, and each letter is a quad.
- **Paths:** the processor makes the coverage in the existing rasterizer and uploads it as strips that hold only the
  edges. The inside is a rectangle. This keeps one rasterizer and one look. Doing it in compute shaders is a later step.
- **Pictures:** a texture each, with smaller sizes made on the card.
- **Gradients:** a small texture of colours and a formula.
- **Layers, blending and filters:** a texture from a pool for the time of the frame. Blurs run in two passes, at a
  lower resolution when they are wide.
- **Canvas 2D:** the same commands. A page that often reads its pixels back stays on the processor, because every read
  waits for the card.

## Moving without drawing

Elements that animate `transform` or `opacity`, fixed bars and inner scrollers get textures of their own. Then a frame is
a few quads, and it can go on while the page's script is busy. The scroll work already keeps fixed parts apart; this uses
the same parts.

## Memory

At 1920 x 1040, one screen of pixels is 8 MB. At 3840 x 2080 it is 32 MB.

| | Cost |
| --- | --- |
| Strips of the page on the card: the view and half a screen each way | 16 MB at 1080p, the same as the strips in memory today, which then go away |
| Masks of letters, one texture for all tabs | 4 MB, at most 16 |
| Pictures in view | width x height x 4, a third more with smaller sizes; at most 64 MB |
| Pool for layers and blurs | 8 MB while used, given back after two seconds |
| Textures for moving parts | at most three screens, then parts are merged |
| The driver | 30 to 80 MB once for the window (*estimate*). Its device exists already, so most of this is paid today |

On computers without a card of their own all of this is ordinary memory. So:

- Only the tab in front has textures. A tab in the background gives all of them back at once.
- Each picture is kept once: decoded on the processor or on the card, not both.
- There is one limit for all textures, 128 MB at 1080p, and the least recently used ones go first.
- Under memory pressure the page is drawn on the processor again.

## When the card isn't used

There is no usable card, the device was lost twice, the screen is remote, the output is a screenshot, a PDF or a test, or
the page is small and still. For a still page the processor is fast enough and the card can sleep, which saves power. The
processor path therefore stays complete, and remains the reference for tests.

## Steps

1. Record the list and draw rectangles, text and pictures in the window, behind a setting. Measure time and memory on
   Wikipedia, GitHub and MotionMark. Stop here if the gain isn't there.
2. Shadows, gradients, rounded clips, layers and filters.
3. Textures for moving parts, and animations that don't wait for the page.
4. Canvas 2D.
5. Paths in compute shaders, only if uploading them turns out to be the limit.

Pixels will differ slightly from the processor's at smooth edges and in scaled pictures. Tests compare the two with a
small tolerance per pixel, and compare the processor path exactly, as now.

## Open questions

- Whether one list per strip or one per page is cheaper when a page scrolls.
- How long the first use of each shader takes, and whether they can be compiled when the browser is built.
- Whether the window should draw pages in a process of its own, so that a failing driver can't take the window along.
