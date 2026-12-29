# Ghoti.io Shape Scene

Describe a 2D picture once, then draw it as pixels, write it to a file, or ask
which shape is under the mouse. A picture is made of shapes filled and stroked
with colors, gradients, images and patterns, with clips, masks, blending, groups
and filter effects such as blurs and shadows.

Shape Scene holds the picture. It does not draw it: that is the job of an output
library, described below.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

**Contents:** [Which shape library do I need?](#which-shape-library-do-i-need) · [A first look](#a-first-look) · [How it fits together](#how-it-fits-together) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Shape Scene](#working-on-shape-scene)

## Which shape library do I need?

[Shape Geometry](https://github.com/Ghoti-io/shape-geometry) describes single
shapes: paths, curves and outlines. Shape Scene arranges them into a picture. An
output then draws the picture: [Shape CPU](https://github.com/Ghoti-io/shape-cpu)
into pixels, or [Shape DXF](https://github.com/Ghoti-io/shape-dxf) into a CAD
file.

To see your picture you need this library and at least one output. The
[Shape CPU README](https://github.com/Ghoti-io/shape-cpu#a-first-look) has a
complete program that draws a picture and saves it as a PNG.

## A first look

This program, `click.c`, describes a card with a round badge on it. Then it finds
out what was clicked, which needs no output library:

```c
#include <ghoti.io/shape-scene/shape-scene.h>
#include <stdio.h>

int main(void) {
  GSHSCENE_Store * store = NULL;
  GSHSCENE_List * list = NULL;
  const GSHSCENE_Resource * card = NULL;
  const GSHSCENE_Resource * badge = NULL;

  GSHSCENE_Primitive card_shape = {
      .kind = GSHSCENE_PRIMITIVE_RECT, .w = 200, .h = 100};
  GSHSCENE_Primitive badge_shape = {.kind = GSHSCENE_PRIMITIVE_ELLIPSE,
      .cx = 200, .cy = 0, .rx = 20, .ry = 20};
  GSHSCENE_Paint blue = {
      .kind = GSHSCENE_PAINT_SOLID, .rgba = {0.1, 0.3, 0.8, 1.0}};
  GSHSCENE_Paint red = {
      .kind = GSHSCENE_PAINT_SOLID, .rgba = {0.9, 0.1, 0.1, 1.0}};

  // The store keeps the shapes. The list says how to paint them, back to front.
  GSHSCENE_Result r = gshscene_store_create(NULL, NULL, &store);
  if (r == GSHSCENE_OK) {
    r = gshscene_store_intern_primitive(store, &card_shape, &card);
  }
  if (r == GSHSCENE_OK) {
    r = gshscene_store_intern_primitive(store, &badge_shape, &badge);
  }
  if (r == GSHSCENE_OK) {
    r = gshscene_list_create(NULL, NULL, store, &list);
  }
  if (r == GSHSCENE_OK) {
    r = gshscene_list_fill(list, card, NULL, GSHGEOM_FILL_NONZERO, &blue, 0, 0);
  }
  if (r == GSHSCENE_OK) {
    r = gshscene_list_fill(list, badge, NULL, GSHGEOM_FILL_NONZERO, &red, 0, 0);
  }
  if (r == GSHSCENE_OK) {
    r = gshscene_list_close(list);
  }

  const char * names[] = {"card", "badge"};
  const int clicks[][2] = {{20, 50}, {195, 5}, {300, 50}};
  for (size_t i = 0; r == GSHSCENE_OK && i < 3; i++) {
    int x = clicks[i][0];
    int y = clicks[i][1];
    // Points are counted in 1/64 of a pixel. This is the center of the pixel.
    GSHSCENE_Pick_Params ask = {.point = {64 * x + 32, 64 * y + 32}};
    GSHSCENE_Pick * pick = NULL;
    r = gshscene_pick_list(NULL, list, &ask, &pick);
    if (r != GSHSCENE_OK) {
      break;
    }
    printf("(%d, %d):", x, y);
    for (size_t j = 0; j < gshscene_pick_count(pick); j++) {
      GSHSCENE_Pick_Entry hit;
      if (gshscene_pick_entry(pick, j, &hit) == GSHSCENE_OK) {
        printf(" %s", names[hit.chain[0]]);
      }
    }
    printf("\n");
    gshscene_pick_destroy(pick);
  }
  if (r != GSHSCENE_OK) {
    fprintf(stderr, "%s\n", gshscene_result_string(r));
  }

  gshscene_list_destroy(list);
  gshscene_resource_release(badge);
  gshscene_resource_release(card);
  gshscene_store_destroy(store);
  return r == GSHSCENE_OK ? 0 : 1;
}
```

It prints what is under each click, topmost first:

```
(20, 50): card
(195, 5): badge card
(300, 50):
```

## How it fits together

- A **store** keeps the things a picture is made of: paths, stroke styles,
  gradients, images. Each one is a **resource**. Put the same shape in twice and
  you get the same resource back.
- A **list** is one picture: fill this, stroke that, clip here. You close it when
  it is done. After that it cannot change.
- A **sink** is an output. It takes a closed list and draws it. Every output
  library gives you one, and they are all used the same way.
- A **scene** is for pictures that change over time. It remembers versions, tells
  you which part of the picture changed, and makes the list for you. If you
  redraw everything each frame, you don't need one.

## Get it

Shape Scene comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o click click.c $(pkg-config --cflags --libs ghoti.io-shape-scene-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## What's in the box

### Make a picture

| I want to... | Header | Start with |
| --- | --- | --- |
| Keep a path to draw with | [`resource.h`](include/ghoti.io/shape-scene/resource.h) | `gshscene_store_create()`, `gshscene_store_intern_path()` |
| Keep a rectangle, rounded rectangle or ellipse | [`primitive.h`](include/ghoti.io/shape-scene/primitive.h) | `gshscene_store_intern_primitive()` |
| Fill, stroke, clip and group | [`list.h`](include/ghoti.io/shape-scene/list.h) | `gshscene_list_create()`, `gshscene_list_fill()` |
| Choose line width, joins, caps and dashes | [`stroke.h`](include/ghoti.io/shape-scene/stroke.h) | `gshscene_stroke_style_init()` |
| Draw one picture many times inside another | [`resource.h`](include/ghoti.io/shape-scene/resource.h) | `gshscene_store_intern_picture()`, `gshscene_list_instance()` |
| Tilt a picture in perspective | [`projective.h`](include/ghoti.io/shape-scene/projective.h) | `gshscene_list_projective()` |
| Clip to several shapes at once | [`clip_union.h`](include/ghoti.io/shape-scene/clip_union.h) | `gshscene_store_intern_clip_union()` |

### Color it in

| I want to... | Header | Start with |
| --- | --- | --- |
| Use a solid color or a gradient | [`paint.h`](include/ghoti.io/shape-scene/paint.h) | `GSHSCENE_Paint`, `GSHSCENE_Gradient` |
| Draw an image | [`image.h`](include/ghoti.io/shape-scene/image.h), [`image_paint.h`](include/ghoti.io/shape-scene/image_paint.h) | `gshscene_store_intern_image()`, `gshscene_store_intern_image_paint()` |
| Repeat a tile | [`pattern.h`](include/ghoti.io/shape-scene/pattern.h) | `gshscene_store_intern_pattern()` |
| Fill with hatch lines | [`hatch.h`](include/ghoti.io/shape-scene/hatch.h) | `gshscene_store_intern_hatch()` |
| Fade a group with a mask | [`mask.h`](include/ghoti.io/shape-scene/mask.h) | `gshscene_store_intern_mask()` |
| Blur, add a shadow, or adjust colors | [`filter.h`](include/ghoti.io/shape-scene/filter.h) | `gshscene_store_intern_filter()` |

### Use the picture

| I want to... | Header | Start with |
| --- | --- | --- |
| Draw it with an output | [`sink.h`](include/ghoti.io/shape-scene/sink.h) | `gshscene_sink_render()` |
| See what an output could not draw | [`report.h`](include/ghoti.io/shape-scene/report.h) | `gshscene_report_create()`, `gshscene_report_summary()` |
| Find what is under a point | [`pick.h`](include/ghoti.io/shape-scene/pick.h) | `gshscene_pick_list()` |
| Change a picture over time | [`scene.h`](include/ghoti.io/shape-scene/scene.h), [`edit.h`](include/ghoti.io/shape-scene/edit.h) | `gshscene_scene_create()`, `gshscene_edit_upsert()` |
| Find what changed between two versions | [`diff.h`](include/ghoti.io/shape-scene/diff.h) | `gshscene_diff()` |
| Write an output of my own | [`sink.h`](include/ghoti.io/shape-scene/sink.h) | The rules at the top of the header, and [`dump_sink.h`](include/ghoti.io/shape-scene/dump_sink.h) |

[`shape-scene.h`](include/ghoti.io/shape-scene/shape-scene.h) includes them all.
There is an example program for most of these in [`examples/`](examples). Start
with [`frame.c`](examples/frame.c), or with [`retained.c`](examples/retained.c)
for a picture that changes.

## Good to know

- **Release every resource you were given.** Lists and other resources hold their
  own reference, so you can release yours as soon as you have used it.
  `gshscene_resource_release()` accepts `NULL`, as do the `..._destroy()`
  functions.
- **Zeros are not always harmless.** A `GSHSCENE_Paint` full of zeros is
  invisible, because its alpha is 0. So is a `GSHSCENE_Group` whose `opacity` you
  forgot to set to 1.
- **Colors are plain, not premultiplied.** Red, green, blue and alpha run from 0
  to 1, and are read in the color space of the target unless you name another.
- **Not every output can draw everything.** It skips or approximates
  what it cannot do, says so in the report, and still returns `GSHSCENE_OK`. Read
  the report, or set `GSHSCENE_RENDER_STRICT` to get an error for anything
  skipped.
- **y points down**, as on a screen. Outputs that work the other way up convert it
  for you.
- **Size is limited.** There are caps on the number of items, nesting and memory. Pass a `GSHSCENE_Limits` to change them, or `NULL` for the defaults.
- **Threads:** a store and its resources can be shared. Build a list from one
  thread; once closed, any thread can read it.

## Learn more

[Design](documentation/design.md) gives the exact rules for every kind of item,
paint, blend and output. For the full reference, run `make docs` and open
`docs/html/index.html`.

## Platforms and status

Shape Scene has not had its first release, so its API can still change.
Everything listed above works. Not implemented:

- an output that uses the graphics card. The names for one are reserved.
- color profiles in paints, and bicubic color in a mesh of patches
- a file format for saving a scene. The dump functions are for debugging.

| Platform | State |
| --- | --- |
| Linux | The main platform, tested with every change. Also tested on 64-bit Arm. |
| Windows | Built with MinGW, and its results compared with Linux under Wine, not on Windows itself |
| macOS | Has build support, but no confirmed test results |

## Working on Shape Scene

Shape Scene needs these libraries, which the suite installs for you:

- [CUtil](https://github.com/Ghoti-io/cutil), for memory allocation and thread
  tools
- [Shape Geometry](https://github.com/Ghoti-io/shape-geometry), for paths and
  strokes
- [Color](https://github.com/Ghoti-io/color), for color spaces
- [Image](https://github.com/Ghoti-io/image), for the pixels it paints with
- [Math](https://github.com/Ghoti-io/math), for functions that give the same bits
  on every machine

The tests also need [GoogleTest](https://github.com/google/googletest) and
Python 3, and the fuzzers need Clang.

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
make -C libs/shape-scene test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests and the build checks |
| `make test-asan` | Runs them with memory and undefined-behavior checks |
| `make run-examples` | Builds and runs the example programs |
| `make check-corpus-hash` | Checks that results still match the stored ones, bit for bit |
| `make fuzz` | Builds and runs the fuzzer |
| `make help` | Lists everything else |

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
