# Design

**Status:** the waist (resources, lists, the immediate-mode recording path, hash and dump), the
retained scene above it (versions, edits, identity, merge, diff and damage), and what a scene means when
it is drawn (color, paint, composition and order, below) are implemented, and so is the sink contract
with its report and the test sink (story 13a). The first real sink, shape-cpu's, is story 13b. Runs from a
font reach the waist through a face resource and the glyph path provider seam (story 14a, below); `font`
implements the provider in story 14b. Gradients (color-paint story P1: the resource, the paint, G1 to G13, the one
conversion of their stops at draw time, the notices of what draws nothing) are implemented scene-side; shape-cpu draws
them in story P2. Blend modes (color-paint story P3: the fifteen modes of W3C Compositing and Blending Level 1 as
composite operators 13 to 27, B1 to B14) are implemented scene-side: the scene names, validates, hashes and plans them,
and a sink composites them. Strokes (strokes story S1: a centerline plus an interned style, SK1 to SK14, below) are being
added to the waist: the style resource, the stroke item and node, their bounds and damage, the sinks' capabilities for
them and the planning pass are implemented, and the test sink records them; shape-cpu refuses every stroke until it
draws them (strokes story S4).

The shape family waist: resources and lists, and the versioned scene above them.

The dependency rules and the determinism gates that bind this library are in the Makefile's header
comment and in `tools/`: `check-fp-contract`, `check-edges`, `check-libm` and `check-no-x87`, each shown
to fail on a planted violation by `make check-gates`.

The tests are shown to fail on planted defects by `make check-planted` (`tools/check-planted.py`): each plant is one literal
replacement in a source or a public header, and one of the tests it names must fail on the library built with it, while the
unplanted build passes them all.  The generated plants (`tools/scene-plants.json`, `tools/sink-plants.json`) are addressed by
the line their text is on.  A plant that does not apply to the sources as they are proves nothing, so `make check-plant-anchors`,
which is part of `make test` and builds nothing, applies every plant to the text it names and fails, naming the plant, when that
text occurs other than once, when the replacement changes nothing, or when a test it names does not exist; it is itself shown to
refuse a no-op, a never-matching, an ambiguous and a moved anchor.  After a source edit moves lines, `tools/relocate-plants.py`
puts the line-addressed plants back and takes out, with the reason, the ones whose line was edited, and
`tools/gen-scene-plants.py --lines` writes the candidates for the edited lines, to be swept and kept when a test catches them.

## Resources

A resource is immutable content, held by handle. `GSHSCENE_Store` interns by content: the table is
indexed by a hash (the content hash, or what an injectable function maps it to, which is how a test
plants a collision), and a candidate is the same resource only if its content is equal bit for bit.
A hash alone never decides. A miss builds the copy outside the store's lock and looks again before it
links, so two threads interning equal content get one handle. A handle is retained and released
atomically, and a lookup never takes a reference from a count of zero, so a resource whose last
release has begun cannot be resurrected. The id of a resource comes from a per-store counter and is
never reused; a sink's cache is keyed by it (a pointer can be reused by the allocator), and drops an
entry from the release listener. The store lives until its last resource is released.

Content is copied in: a path is copied, arcs included, into a path of the store's allocator, a glyph run's array is
copied, a picture is a closed copy of a list. A resource that names others (a run of outlines, a
picture) holds a reference on each, so equality compares them by handle.

A face (story 14a) is a resource too: a font's key, a face index and normalized variation coordinates as
F2.14 (trailing zeros dropped, so equal instances are one handle), with the provider's binding as a
non-content field: the first intern of a content builds the face, asks `face_info` once and retains the
binding, and the face's last release releases it once. A run from a font names a face handle, which it
holds. The formats are per kind, and every kind's is 1 until the suite's first release: a change before it changes
format 1 in place, so the face replacing the key left a glyph run's format at 1.

A palette (story 14c, N14) is a resource too: a table of at most 65,535 colors, each straight `double`s and a
space, interned by content. A font's CPAL reaches it through the float-free `gshscene_store_intern_palette_rgba8`
(fixed.h): each 8-bit component becomes `c / 255`, the double nearest (one correctly rounded division of two exact
integers, so every target gives the same bits; the probe checks it), and the space is sRGB, which is what CPAL
states.

A gradient (color-paint story P1, G1) is a resource too: a kind (linear, radial, sweep), its geometry in gradient
space, a 2D map into the item's local space, a color line of stops (an offset and a solid, foreground or palette paint),
an extend for each end of the line (pad, repeat, reflect, or nothing drawn there), an interpolation space and a premultiplied flag, interned by content with its stops sorted stably by offset
and `-0` stored as `+0`, so equal gradients are one handle and a writer or a GPU sink dedupes them by id. Nothing in it
is converted: the stops are kept as given and hashed as given, so a better `gmath_pow` changes pixels and never handles.

A stroke style (strokes story S1, SK1 to SK3) is a resource too: a width and its space, a join and its miter limit, a
cap, what a subpath of zero length draws, a dash array with its offset and scope, an alignment and its fill rule, and a
a width profile (a resource of its own, below), interned in a canonical form (an all-zero or negative dash array is solid, an odd one is
doubled, a field that does not apply takes its default, `-0` is `+0`), so one drawing is one handle and one hash.

An image (rules IM1 to IM14, `image.h`) is a resource too: a raster's samples as they were imported, with the
descriptor that says what they are, interned by content. See "Images" below.

## Tags (normative; TG1 to TG4)

A writer of tagged documents has to know which part of the caller's structure each item belongs to. An item carries an opaque
`uint32` tag, 0 for none (`list.h` states the rules; a scene node carries one too). It is beside the content, as a run text
is: no hash, equality, dump or pixel depends on it, and a picture differing only in tags is a picture of its own.

## The text of a run (normative; RT1 to RT6)

A glyph run holds glyph ids and positions. A writer that keeps text as text needs the characters, and they are a layout's
to know, so a **run text** carries them beside the run: a resource of the store (`resource.h` states the rules) holding
UTF-8 text in logical order and, for each glyph in the run's order, the byte offset at which its cluster starts.

- A cluster's characters run to the next larger offset any glyph has, so a ligature, a base with its marks and
  right-to-left text are all the same spelling. The clusters divide the text: no character is left out.
- An empty text says the glyphs stand for no characters (a shadow, a stroke over the fill that carries them). No run
  text says nothing, and a writer may recover characters from the font.
- It is named by a list item (`gshscene_list_set_text`: a fill, stroke or clip push of a glyph run) or a scene node, and
  is **not content**: no hash, equality, dump or pixel depends on it, and a sink may ignore it.
- Interning a list as a picture keeps it: lists equal but for it are two pictures with one content hash.
- A front end that drops glyphs from a run takes the text of those left with
  `gshscene_store_intern_run_text_subset`.

It is a resource rather than a field of the run because equal runs are one handle: the same glyphs can stand for
different characters (a space and a no-break space may be one glyph).

## Lists

A list is an arena (chunks from the maker's allocator) with the items in segments of 16, 32, 64, ...
so an item never moves and indexing is a shift. It holds one reference on every resource it names, so
a handle is never reused while a list references it, and frees the lot in one call. Clips and groups
nest and are checked at the record call; `close` checks that none is open and seals the list. Every
limit is checked where its quantity grows (`ERR_LIMIT`, the list as it was), including the expansion
count that bounds a picture of instances of pictures.

## Arcs in a path resource and named primitives (normative; shapes story A2)

**PS1 Arcs in a path resource.** `gshscene_store_intern_path` copies a path with `gshgeom_path_copy` and compares with
`gshgeom_path_equal`, the geometry library's own, so an arc is interned, copied, compared and hashed (`gshgeom_path_hash`) as a path
of lines is, and a verb the geometry library learns later needs no case here. A path with no arc hashes as it always did. A 3D
path with an arc cannot be built. **PS2 No arc is read as its chord.** The outline of a glyph with an arc is mapped as an arc
(`gshgeom_arc_map`: an arc under an affine map is an arc, circular only under a similarity) and, when that map refuses the arc as
invalid (a map that collapses the plane has no arc image), as the arc's exact pieces, each a rational quadratic; the image-paint
rectangle predicate reads `M L L L Z` and is false for a path with an arc, as for a curve. **PS3 Accounting.** An element is accounted
`GSHSCENE_BYTES_PER_PATH_ELEMENT` (160) whatever it is. An arc takes an element (24 bytes), four points (96) and two scalars (16), 136 bytes, in a
copy that is sized to its contents (`gshgeom_path_copy` reserves once, so no capacity doubling adds to it); a test counts the bytes the store
allocates for a path of arcs and holds the difference per arc to the figure. The fixed costs (the resource, the path's header, the
table) are the formula's base, not a measurement. **PS4 Dump.** A path resource dumps as `gshgeom_path_dump`'s text, whose arc line is the geometry library's.

**A primitive** is a tag on a path resource: the resource kind stays `PATH`, and `gshscene_store_intern_primitive` builds the path
with the geometry library's builders (`shapes.h`: lines and quarter arcs, SVG 2's start point and the positive direction, the
four Canvas `rect` sign cases as two flips, radii that overlap refused on an exact sum) and tags it with the kind, the flips and the
parameters it was built from. **PR1** The tag is set there and nowhere else: a resource is immutable and held by handle, so a tag cannot
outlive an edit, and no function attaches one to an existing path or infers one from geometry (**PR8**): the same geometry interned as
a path is an untagged handle, another resource. **PR2** The refusals come in this order: `INVALID` (a NULL, a kind that is `NONE` or past
the enum, a flip that is not 0 or 1, a non-finite number, a negative size or radius, an ellipse radius that is not positive, radii that
overlap on a side), `LIMIT` (a coordinate past `GSHGEOM_COORD_LIMIT`, the element
limit, the byte limit), `OOM`. **PR4** A corner with a zero component is square and canonical `{0, 0}`, and a rounded rectangle with no
round corner and no flip is a `RECT` (equal geometry is equal content; a flipped one stays a rounded rectangle, below). **PR7** The tag is content: the path resource's hash, for a tagged path
only, follows the path's own hash with `u8` the kind, `u8` the flips (bit 0 `flip_x`, bit 1 `flip_y`) and the canonical parameters as
`f64`; equality compares them bit for bit; the dump gains a line `primitive kind=<name> flip_x=N flip_y=N` and the parameters as 16
hexadecimal digits each. **PR12** So equal content is one handle, a parameter that differs in one bit, a kind or a flip is another, and
a tagged path and its untagged copy are two. `tools/gen-scene-vectors.py` states the hash and the dump a second time, writing
the elements of the rounded rectangle, the ellipse and the flipped rectangle with plain arithmetic.

**PR9 The tag never changes coverage.** A sink draws a path resource by its path; the tagged path and its untagged copy render bit for
bit alike, under any flips, fill rule, map and stroke. **PR10** The test sink's configuration has a `records` field (default none,
and then its dumps are what they were): `PRIMITIVES` follows a fill, clip or stroke of a tagged path with the tag and its parameters, so
that a writer can emit `<circle>`, `<ellipse>`, `<rect>` or `re`; `ARCS` follows it with a line for each arc element, naming the circle (centre,
radius, sense) of a circular arc under a map that keeps it one, which is what G2 or G3 needs, and `circular=0` for any other, never the chord.
No capability bit and no report reason is added: a sink that does not read the tag does not know it exists.

**A rounded rectangle's flips are Canvas `roundRect`'s, not `rect`'s.** With a negative width or height Chromium sends the radii to the
mirrored corners (so `r` is in the order the sign case visits the corners) but starts the path after the normalized box's top-left radius,
clockwise for an even number of negative sizes and counter-clockwise (the reversal of that path) for an odd number; the HTML Standard says
nothing about it, and Firefox starts an odd number at the other end of the top edge. The geometry library follows Chromium (its `shapes.h`
has the rule and the measurements) and the tag carries the flips, so a writer can say `roundRect` with the signs; a flipped rounded
rectangle with no round corner is still a rounded rectangle, because the same box is a different path from the rect's.

## Hash and dump

The spellings are in `resource.h` and `list.h`, field by field, in `shape-geometry`'s hash
(FNV-1a 64, little-endian fields). `tools/gen-scene-vectors.py` states them a second time with Python's
`struct`, and `tests/known_answers.h` is what it writes. `tools/corpus-hash.c` is the cross-target probe:
`suite/tools/xarch/shape.sh` and `xwin/shape.sh` check its hash on every target. Its stroke section (strokes story
S1: styles read back canonical, SK10's bounds under composed maps in every unit, the notices and features of strokes,
their renders by sinks that draw, expand and refuse them, a retained scene's diff of stroke nodes) folds into a
second hash and count, `stroke-hash` and `stroke-count` in `tests/corpus/scene.hash`, so that adding it left the
first unchanged; both pairs are checked. The image section (store-level interns of images of every layout, sample
type and alpha form, with partial edge tiles, padded strides, takes and collisions) is a third pair, `image-hash` and
`image-count`, for the same reason. The primitives section (random primitives of every kind and flip pair through the store, the tag
read back, the same geometry untagged, paths of arcs) is a pair of its own, `primitive-hash` and `primitive-count`. The pattern
section (random patterns over random tiles through the store, the result of every malformed one, the position of copies at indexes
up to a million and the shared edge of abutting cells, a chain of nested patterns to the picture-depth limit, lists painted with
patterns through the notice and the dispositions, and a retained scene of them) is the ninth, `pattern-hash` and `pattern-count`.

## Recording without floats (fixed.h; story 14c)

A front end whose headers name no floating type (`font`, AD-5) records with `fixed.h`, which is float-free and
read by the same gate as `glyph_provider.h`: a fill or clip push of a run from a font with a **design map** (a chain
of integer ops: affine, translate, scale, rotate and skew in turns, each about a center, every value `v / 2^bits`), a
foreground or palette paint with a fixed alpha, a group push of an operator, the two pops, the count and
**truncation**. Each converts exactly and calls the list's own record call, so the rules and failures are the list's.

The design map is in the face's design units, y up, about the run's first glyph `g`, at the run's scale `s =
size / upem`. Each op's map is shape-geometry's (a rotation in turns, so quarter turns are exact; a skew's tangent is
the sine over the cosine of that rotation), the chain is `gshgeom_map_compose_chain` of them, and with `T = (A, b)`
the item map is `translate(s b_x, -(s b_y))` when `A` is exactly the identity, else the composer's chain of
`translate(g)`, `flip_y`, `(A, s b)`, `flip_y` and `translate(-g)`. No inverse is formed: `diag(s, -s) A diag(s,
-s)^-1` is `diag(1, -1) A diag(1, -1)`, which the two flips compute exactly. A translation stays a translation, so a
run that the design map only moves keeps the fast tier (D2's route).

A **palette entry of `0xFFFF`** (a font's foreground) becomes the foreground paint in the fixed paint, so every front
end lowers it alike; the `double` paint refuses it. **`gshscene_list_truncate`** drops items from a count on as if
they had not been recorded (references released, the open pushes, the expansion and the deepest picture counted
again from the items kept), so a front end that lowers one construct into several items leaves the list with all of
it or none.

## The plane (normative; color-paint story P4)

A paint that no outline bounds (COLRv1's gradient or solid that reaches the root of a graph under a clip box, or under a
glyph through layers) fills what the clips in force allow. The **plane** is the resource a fill names for that: resource
kind 9, no content, so one value per store. Its hash stream is the format and the kind and nothing else; its dump is the
resource line and no payload.

**PL2 Meaning.** A fill of the plane paints its paint at coverage 1 at every point the clips in force allow, inside the
target's extent and damage, so a clip's antialiased edge is weighted once and never squared (the reason it is a resource
and not a large rectangle: a rectangle has an edge of its own, which the clip's would multiply, or which a writer must
spell with huge coordinates). The item's map does not move it, as it has no outline; it is the paint's item map exactly as
for a path (a gradient's own map composes behind it, G-rules; a map that cannot be inverted draws a gradient nothing).
The fill rule is checked and has no effect. **PL3** It is the shape of a fill only: as a clip push, a stroke's centerline,
a run's member or a retained scene's node it is `ERR_INVALID` at the call, and a 3D map on its fill is `ERR_UNSUPPORTED`.
**PL4 Bounds.** A plane has no box. It is *unbounded*, which is not empty (an empty box draws nothing); no consumer sizes
anything from it, and a sink uses the region it draws, which the target's extent and the sink's own limit bound. **PL5
Retained scenes.** No node names a plane, so a scene's emission never produces one and its damage never meets one; if a
later story lets a node name one, an occurrence of it makes the damage unbounded. **PL6 The test sink** records the fill
with the box `*`, applies no `max_extent` to it (a limit on an item's box, which a plane has none of), and stamps the clip
region in force, inside a group adding it to what the group gathers. **PL7 `shape-cpu`** fills the region it draws,
weighing each pixel by the clips alone. **PL8 Writers and GPU sinks** with no native fill of the clip region fill their
own extent (the raster, the page's media box, the document's viewport, the canvas) in the target's coordinates, with the
item map applied to the paint only: PDF draws a gradient plane as `sh` and a solid one as `re f` over the media box, SVG a
`rect` over the viewport, Canvas a `fillRect` over the canvas, a GPU sink a full-target quad, each inside the clip. The
extent's edges are the target's own, outside every visible pixel, so no edge is weighted twice. A sink with no extent
reports the fill as it reports any fill it does not draw; there is no reason of its own, and no capability flag.

`fixed.h` records it without floats: a fill of the plane (`gshscene_list_fill_plane_fixed` and the gradient form) whose
design map is placed for a run exactly as a run's fill is; a **clip of a rectangle in a run's design space**
(`gshscene_list_clip_push_design_rect_fixed`: the rectangle built exactly by shape-geometry's fixed builder, the clip's
map the ops' item map in front of `design_to_model`, so a design point under the ops lands where the run's glyph outline
puts it); and a **group in a stated blend space** (`gshscene_list_group_push_space_fixed`: a primaries and a linear or
sRGB transfer, which the plain push leaves to the enclosing group). `tests/unit/test_plane.cpp` holds each rule.

## Projective instances (normative)

`GSHSCENE_ITEM_PROJECTIVE` (9) draws a picture through a 3 by 3 homography onto a convex polygon, for CSS `perspective` and
`preserve-3d`; every other map stays affine. The rules are numbered PJ1 to PJ12 in `projective.h`, which is their text.
In short: the item holds a picture, an integer window (the texel grid the picture is drawn on, one unit per texel, edge mode
pad), `H` (row-major, invertible, `W > 0` at every polygon vertex), the polygon in picture space (3 to 64 vertices, convex,
inside the window, either winding) and the filters for magnification and minification. A pixel's coverage is the area of the
polygon's image in it; its colour is the picture sampled at the preimage of the pixel centre (nearest, linear, cubic) or the
exact mean over the preimage of the pixel (area). `gshscene_projective_compose` gives the composed `P = T I_1 .. I_k H`. A
sink without `GSHSCENE_CAP_PROJECTIVE` refuses the item (`PROJECTIVE`); a missing filter approximates it (`IMAGE_FILTER`);
the planning pass enters the picture with the texel-grid placement. The item counts 1 toward the expansion, as a masked group
does, and its picture counts toward the nesting as an instance's does. Not built: a retained-scene node, a `fixed.h` variant,
a group drawn through a homography, depth sorting, plane splitting and `W = 0` clipping (the caller's).

## Placeholders (normative; color-paint story P5)

A front end that lowers a construct it cannot express to a list must not leave a gap that only its own return value
admits to: an application that renders the list and reads the render report (the one report of the sink contract, AD-11)
would never learn that something is missing. The mechanism is the waist's, not any front end's, so any lowering uses it.

**PH1 The item.** `GSHSCENE_ITEM_PLACEHOLDER` (8) is a unit that draws nothing. It carries a **source** (`u16`, the front
end, registered in `report.h`: 1 is the OpenType `COLR` paint graph), a **code** (`u16`, nonzero, that front end's own
reason, registered with its name), an **approximated** flag (0, or 1 when the front end recorded a stand-in right after
it), a **box** (`x0 y0 x1 y1`, finite doubles in the item's own space, or none) and the placement map, layer and depth of
any item (N11 orders it as a unit of its sequence). It holds no resource and no paint, so it is a leaf and never a push. A
box is for the application: it lets one draw its own hatch, a missing-glyph box or a tooltip with no change to the scene,
and the library never draws a placeholder itself. In `_hash` and `_dump` it is a new record; no existing spelling moves.

**PH2 Recording.** `gshscene_list_placeholder` takes the fields; `gshscene_list_placeholder_fixed` (`fixed.h`, float-free)
takes the box as integers in a run's design units under a design map, placed exactly as the design-space rectangle clip is.
A zero source or code, an approximated flag past 1, a non-finite or inverted box, a bad map or depth is `ERR_INVALID`, a 3D
map `ERR_UNSUPPORTED`, a limit `ERR_LIMIT`; a failing call leaves the list as it was. A negative zero is stored as a zero.

**PH3 The planning pass.** For a placeholder `gshscene_caps_disposition` answers before, and independent of, every caps
test: `REFUSED` with reason `PLACEHOLDER` (31) when it is not marked approximated, `APPROXIMATED` with the same reason when
it is. No `item_kinds` bit is needed or consulted and no sink claims the kind, so a sink that claims every kind and one that
claims none say the same. A placeholder inside a block the pass refuses (a refused group, an instance) is skipped with the
block, as every item is, and the block's entry stands. **PH4 The entry** is the item's chain, `second` =
`source << 16 | code`, `depth` 0. `gshscene_placeholder_string(source, code)` names the pair (`"colr:unbounded"`,
`"colr:no-record"`, `"colr:walk-limit"`; source 2, a PDF front end: `"pdf:text"`, `"pdf:xobject"`, `"pdf:image"`,
`"pdf:shading"`, `"pdf:color"`, `"pdf:damage"`; otherwise `"unknown"`) so a reader of a report can print it without the front end.

**PH5 Strict and best effort.** A `REFUSED` placeholder under strict is `ERR_REFUSED` before the sink is called, the target
untouched; best effort returns `OK` and draws everything else; an `APPROXIMATED` one never fails a render. The entry cap and
the overflow counters apply to it as to any entry. **PH6 No sink draws it, none may drop it.** A sink's `render` treats the
item as drawn nothing and writes no entry of its own (the plan has); it counts as zero work, and a damage rectangle does not
change whether it is reported, as a refusal does not depend on the damage (S4). A writer may leave a comment or a tagged
empty element for it, its choice, stated in its own documents; nothing requires it.

**PH7 The retained scene.** `GSHSCENE_NODE_PLACEHOLDER` (5) carries the same fields in `GSHSCENE_Node.placeholder`; the
box of a node with none must be zero, so a node has one spelling. Emission yields the item under the node's composed map; a
group's clip or opacity applies to nothing, there being nothing to draw, and the chain of a report entry is the emission's.
Edits set and clear its fields, `diff` compares them, and a version's hash covers them. A placeholder contributes no damage:
it changes no pixel. **PH8** `tools/gen-scene-vectors.py` and `tools/gen-sink-vectors.py` state the record, the entries and
the hashes a second time; the test sink writes `P class=N reason=N source=N code=N approx=N map=<hash> box=...` for each
placeholder (`dump_sink.h`), the same in every configuration.

## Images (normative; masks-images-patterns story I1)

An image is raster content the scene holds by handle: the samples of a decoded picture, kept exactly as imported, so
that a sink can sample them, a writer can embed them and a GPU sink can upload them by id. The rules are numbered
IM1 to IM14 and live in `image.h`; this section says why they are what they are.

**What is stored (IM1).** `{width, height, layout, sample type, bits, alpha form, alpha-only, space, samples}`. The
layout is the number of samples per pixel (gray 1, gray-alpha 2, RGB 3, RGBA 4), interleaved. The sample type is
`UNORM` at 8, 12 (right-justified in a `uint16_t`) or 16 bits, or `FLOAT` at 32. Gray-alpha is a pinned value that is
refused until the image library has the model; a front end expands it to RGBA. Indexed, CMYK, YCbCr, Lab, planar,
signed and unsigned integer and 1, 2, 4 and 10-bit images are `ERR_UNSUPPORTED`: the front end expands the sub-byte
ones (`v * 255 / (2^n - 1)` is exact for 1, 2 and 4 bits), and the others wait for a color model at the waist.
**Nothing is converted at intern:** premultiplying, widening 12 bits, normalizing or clamping a float would make two
different facts one and lose what the front end said, and every conversion has a place that can do it later (the
sink) and a definition (the paint that samples the image).

**Equality (IM8).** Equal descriptors and equal samples as values, compared tile by tile after the hashes agree; a
hash alone never decides. A sample one bit apart, a straight image beside its premultiplied twin, the alpha-only mark
and the color space each make another image, and so do `-0` and `+0` in a float image (the bytes are kept). Padding
and stride are not content.

**Tiles (IM6) and the hash (IM7).** The grid is 64 by 64 texels, edge tiles partial. A tile's hash covers its
dimensions and its samples as *values* (`u8`, `u16`, or the float's `u32` bit pattern, least significant byte first),
never as the host stores them, so a big-endian host hashes the same image the same. The image's hash covers the
descriptor, the tile edge and the tile hashes in order. A later copy-on-write edit rehashes only the tiles it touched;
that editing API is not built, and the tile is logical: the samples are one row-major buffer, read by row (IM11).

**Import (IM9).** A copy packs the samples tightly into the store's own allocation. A take keeps an owned raster and
reads its rows in place, so the largest object a scene holds is not duplicated at the moment memory is scarcest; the
raster is destroyed at the image's last release, after the release listeners have run. A take of content a live image
already has returns the live handle and destroys the raster; a refused take leaves the raster with its caller.

**Samples (IM3).** Every bit pattern of an 8- or 16-bit sample is a value. A 12-bit sample above 4095 and a
non-finite float are refused, and so is the alpha of a float image (or an alpha-only image's one channel) outside
`[0, 1]`. A float color has no magnitude bound: HDR content is routinely above the bound a recorded color keeps, and
the decode saturates it when it is used. A premultiplied color above its alpha, and a color under zero alpha, are
legal data.

**Alpha-only (IM4) and the color description (IM5).** A gray image marked alpha-only has one channel read as alpha
and takes its color from the paint that uses it; its space is the zero value. The space is given by the caller: the
zero value (the target's space, which is what a PDF `DeviceRGB` image stands for) or a space the library carries.
Nothing is guessed from the raster: `gshscene_image_space_from_raster` reads a raster's description when that is what
a front end wants, and it refuses a description that does not state its gamut or transfer, and any ICC profile (a
front end that identified a profile passes the space it identified).

**Limits (IM10).** At most 2^16 texels along a side, at most 2^28 texels, and the accounted bytes (the base, the
sample bytes and 16 for each tile) within the store's `max_bytes`. All three are decided in 64-bit arithmetic before
a sample is read or anything is allocated; the checks run in the order invalid, unsupported, limit, sample values,
out of memory, so a hostile size over a small buffer reads nothing.

**What an image is not (IM14).** It is not a shape: a fill, a clip, a stroke centerline, an instance or a glyph
run's outline that names one is `ERR_INVALID`. Nothing in a list can name an image yet; the paint that samples one,
and the sinks that draw or embed it, are separate work.

## Image paints (normative; masks-images-patterns story I2)

An image (above) holds samples; an **image paint** says how a fill takes its color from them, and a fill names it with a paint
of kind `IMAGE` (4), exactly as it names a gradient. The rules are numbered IP1 to IP18, live in `image_paint.h`, and are
checked by `tools/image-oracle.py`, which restates every sampling rule in exact rationals and shares no code with the
library, against `tests/ref_image.h`, the library's own evaluator of them in `double`.

**The resource (IP1).** `{image, window, map, extend x, extend y, magnify, minify, filter space, tint}`, interned by content
as resource kind 10. The window is an integer rectangle of texels; the all-zero window means the whole image and the store
keeps the explicit rectangle, so one drawing has one spelling. The map takes image space to the item's local space and is held
to the same band as a gradient's (each entry zero or of magnitude in `[2^-64, 2^64]`, a limit decided after every validity
check). The tint is present exactly when the image is alpha-only (a stencil without a color, or a color image with a tint,
is invalid); a stencil's filter space does not apply and is stored as zero, so a stencil painted with and without a stated
space is one paint. A zero filter space means the image's own space, whatever that is.

**What a sample means (IP2 to IP7).** Texel `(i, j)` covers `[i, i + 1) x [j, j + 1)` with its centre at `(i + 1/2, j + 1/2)`,
y down. A texel decodes to `v / (2^n - 1)` or a saturated float and is premultiplied in its own space (a premultiplied image
is taken as stored, an additive pixel included). The filters act on premultiplied values in the filter space `F`, componentwise,
and the result is taken to the layer's space as N3 takes a premultiplied value. The edge mode acts on **taps**, not on
coordinates, so the same four modes serve all four filters and no texel outside the window is ever read. The cubic filter is
Mitchell-Netravali with `B = C = 1/3`, clamped componentwise to the range of its sixteen taps: it never overshoots, and it is
not interpolating (at a texel centre its weights are `1/18, 8/9, 1/18`), which is why a unit-scale draw is not magnified.

**Which filter (IP8).** Per item and never per pixel, by `gshgeom_map_stretches_every_direction` on the composed map: the
magnify filter when the smallest singular value exceeds 1, the minify filter otherwise, an exactly unit scale and a map that
stretches one direction and shrinks another included. A determinant would call a 7 by 0.3 map a magnification.
`gshscene_image_filter_of` gives it to a sink, composing the chain as `gshgeom_map_compose_chain` does.

**What draws nothing (IP11).** A fill, or a stroke, whose chain has a map of exactly zero determinant is noticed by the one
predicate `gshscene_paint_notice` (it was the gradient notice; it takes every paint that names a resource), and a sink skips by
it. There is no other degenerate image paint: a zero alpha multiplier is a legal paint.

**A drawn image (IP14).** `drawImage`, `<image>`, a CSS background and a PDF image operator lower to a fill of the destination
rectangle with an image paint and `PAD` on both axes. A writer recognizes that shape with `gshscene_image_fill_is_draw`, which
asks that the path be one closed subpath of four lines whose points are, as doubles, the window's corners mapped by the paint's
map (in either winding, from either corner), and the front end builds that path with `gshscene_image_paint_rect_path`, so
it can always satisfy the predicate. Nothing is compared within a tolerance: two writers cannot disagree about the same fill.

**Sinks (IP15).** A sink states what it draws in three caps fields and one flag: `image_filters`, `image_extends`,
`image_formats` (a sample type, a layout and the alpha-only mark are one bit each) and `CAP_IMAGE_FILTER_SPACES`. In the planning
pass, after the gradient refusals: an image paint a sink cannot draw (an edge mode or a format it lacks, or no image
capability at all) is **refused**, `IMAGE`, with the missing features in the entry's `second` (the extends in bits 0 to 3, the
formats from bit 4); then among the approximations, the filter the item's map calls for, if the sink has not got it
(`IMAGE_FILTER`), and a stated filter space the sink does not filter in (`IMAGE_FILTER_SPACE`). A sink without the caps
never draws an image wrong: under strict the render fails before the target is touched, and `shape-cpu` refuses every
image paint until it draws them. The test sink records an image once per render, `M <id> <hash> ...`, then each paint once,
`J <id> <hash> image=<id> ...`, and a fill names its paint `img=<id>`.

**Precision (IP12).** The sampling domain is the image-space points within `2^32` texels of the origin; a sink samples inside it
or refuses the fill as its own resource limit. The oracle's vectors state a tolerance for each answer, the larger of `1e-12` and
`2^-47` times the **condition sum** of the weighted sum (the sum of the weights times the largest magnitude each tap passes
through), because a weighted sum of `n` terms in any order is only good to `n 2^-53` of that: a texel of magnitude `2^64` (a
float saturated) costs the small components of its pixel about `2048` through a gamut matrix, in any double evaluation, and
no sink can be asked to do better than the arithmetic allows. A `NEAREST` answer within `2^-16` of a texel boundary may take
either neighbour.

## Patterns (normative)

A **pattern** repeats a picture on a lattice: SVG's `<pattern>`, a PDF tiling pattern, CSS `background-repeat` (`space` and
`round` included) and a Canvas pattern are all one. A pattern resource names a **tile**, a closed picture of the same store in
**pattern space** (y down), and a fill or a stroke names the pattern with a paint of kind `PATTERN` (5), as it names a gradient or
an image paint. The rules are numbered PT1 to PT14, live in `pattern.h`, and are checked by `tools/pattern-oracle.py`, which
states the lattice picture in exact rationals and shares no code with the library, against `tests/ref_pattern.h`, the library's
own evaluator of it in `double`. The sink contract below (S22) says what a sink does with them. There are no pixels here: a sink
that draws patterns is measured against the oracle's vectors (`tests/pattern_vectors.h`, installed).

**The resource (PT1).** `{tile, cell, x_step, y_step, repeat_x, repeat_y, map, has_tint, tint}`, interned by content as resource
kind 12. The cell is the rectangle `[x, x + w] x [y, y + h]` of pattern space. The steps are the lattice spacing: the copy
`(i, j)` is the tile translated by `(i x_step, j y_step)` and has the cell `[x + i x_step, x + i x_step + w] x [y + j y_step,
y + j y_step + h]`. A step equal to the size abuts the cells, a larger one leaves a gap, a smaller one overlaps them (PDF's
`XStep` and `YStep` may be smaller than the cell). `repeat_x` and `repeat_y` are 0 or 1; 0 draws only index 0 on that axis
(`repeat-y` and `no-repeat`), and a step on an axis that does not repeat is not used: it neither makes cells overlap nor makes the
pattern degenerate. The map takes pattern space to the local space of the item that paints with it, exactly as a gradient's does.
An empty tint is a **colored** pattern; a tint (a solid, foreground or palette paint, with `has_tint` 1) makes it **uncolored**,
PDF's `PaintType` 2. A tint beside a `has_tint` of 0 is invalid, and a colored pattern stores the zero paint.

**Validity and bounds (PT2).** Checked in this order, so that a caller always meets the first fault: every double finite and every
enumeration in range, the tile a picture of this store, the size and the steps not negative, the map valid, the tint given
exactly when `has_tint` is 1 (`INVALID`); a 3D map or a reserved tint space (`UNSUPPORTED`); then the bounds (`LIMIT`): each of
`x, y, w, h, x_step, y_step` and every entry of the map zero or of magnitude in `[2^-64, 2^64]` (G14's band), a solid tint's
components within N1's bound, and the tile's picture depth plus one at most `max_picture_depth`. Zero is a legal size or step and
is PT10's notice, never refused at record. A negative size or step is invalid; a front end that meets one takes its magnitude,
which is the same lattice. `-0` is stored as `+0`.

**Hash and dump (PT3).** After resource.h's two leading fields: `u64` the tile's content hash, `f64` `x, y, w, h, x_step, y_step`,
`u8` `repeat_x`, `u8` `repeat_y`, `u64` `gshgeom_map_hash` of the map, `u8` `has_tint` and, with a tint, `u8` its kind, four `f64`,
its space and `u32` its entry. The dump is `pattern cell=<x> <y> <w> <h> step=<xs> <ys> repeat=<rx><ry> map=<hash> tile=<hash>
tint=<- or kind r g b a space entry>`, every double as 16 hexadecimal digits, then the tile's own list dump. The generator
restates both, and the format stays 1. **One spelling:** a step on an axis whose repeat is 0 is never read (the one copy on the
axis has no neighbour; PT7's selector and PT10's degenerate term look at repeating axes only), so the store keeps the size there
(`x_step` is `w` when `repeat_x` is 0, `y_step` is `h` when `repeat_y` is 0). Two patterns that differ only in such a step are one
handle with one hash and one dump, as two masks that differ only in a field their mode ignores would be; the step is still checked
as an input (finite, not negative), and the bound of PT2 is decided on what is kept.

**The paint and its chain (PT4).** A `PATTERN` paint names the resource in the paint's resource handle; its `rgba[3]` is an alpha
multiplier, and the rest is zero. For an item with the chain `T I_1 .. I_k M` and the pattern map `G`, pattern space maps to the
target by `C = T I_1 .. I_k M G`, composed by `shape-geometry` only. A fill is N7 over the **lattice picture** at the pixel: the
area average over the pixel of the picture rendered into an isolated layer, premultiplied in the layer's space and multiplied by the
alpha multiplier. Unlike a gradient's point-sampled parameter this is what makes a tile finer than a pixel average to the right
color. A gradient or an image *inside* the tile is still a function of the position and is sampled where it is everywhere else:
**at the pixel's center**, in the frame of the copy that holds it (the center mapped by the inverse chain, less the copy's
translation), the value then weighed by the area that copy covers of the pixel. It is not averaged over the area, which would
give a different answer wherever the paint changes across a pixel and would make a tile's gradient disagree with the same gradient
drawn outside a pattern.

**The lattice (PT5).** The copy index is an integer and the translation is its exact product with the step; nothing accumulates, so
the position of copy `(i, j)` carries no error from the copies before it, where adding the step repeatedly is wrong by `i`
roundings. `gshscene_pattern_cell` is the one definition: `left = x + i x_step` and `top = y + j y_step` (one product and one sum),
and, **when the step equals the size, the right edge is `x + (i + 1) x_step`**, the very double the next cell's left edge is, so
abutting cells name the same pattern-space corner and a cell-filling background has no seam; otherwise the right edge is `left + w`.
The copies of a use are those whose mapped cell, a closed convex quadrilateral, meets the use's device bounds; they are painted in
**lattice order**, increasing `j` then increasing `i`.

**Cells that do not overlap (PT6).** Each item of the tile, an instanced picture's items included, is **one element** for all the
copies: its shape at a pixel is the sum of the copies' coverages, each restricted to its cell and to the clips in force for that
copy, and its source is the coverage-weighted mean of the copies' sources. A cell-filling background therefore covers every pixel
across a cell edge exactly once, where compositing the copies one after the other would leave `1 - (1 - a)(1 - b)` at the seam. A
gradient or an image in the tile moves with its copy, so a pixel that holds two copies of it takes the area-weighted mean of
the two copies' center values. A
clip block in the tile is the union of its copies' restricted regions, and a group is one group over all copies, its layer,
opacity, blend mode and composite applied once to the union. A **union clip** in the tile (a clip block named by a `CLIP_UNION`
resource) is formed per copy: its coverage in a copy is the area of the union of the members' regions, each cut to that copy's cell
and to the pixel, and it takes the place of a single clip's area in the copy's weight; the copies' areas add as they do for a single
clip, and the union is never formed across copies. The oracle states this by inclusion and exclusion over the members (the intersection of
convex regions is convex), and the vectors hold overlapping, abutting, spilling, nested and three-member unions in abutting, gapped,
rotated and overlapping lattices.

**Cells that overlap (PT7).** When a repeating axis has a step smaller than the size, the copies are composited in lattice order,
later over earlier. A tile whose blend modes are all Normal is, per copy, an isolated group of the tile with its shapes restricted
to the cell and composited with source-over; a tile that holds another blend mode is one non-isolated, non-knockout group over the
lattice layer in which the copies are drawn in that order. The two give the same pixels for a tile of Normal blend (source-over
is associative), which the oracle's selftest asserts exactly. The restriction to a cell is a **geometric** one, the polygon clip
of `shape-geometry`, not a multiplied coverage: multiplying a coverage by the cell's would break that equality and leave a seam. The
order of overlapping copies is this library's choice, not a claim about any format; at `x_step = w` exactly PT6 holds and one ulp
below it PT7 does, which is the definition and not an error.

**The tile (PT8, PT9).** The lattice layer starts transparent in the layer's blend space and does not depend on the backdrop; a
non-isolated group directly in the tile sees the lattice layer, not the page. A foreground or palette paint in the tile resolves
against the list that draws the pattern, as an instance's does, so an SVG front end resolves `currentColor` in pattern content to a
solid color when it lowers. A palette entry the palette in force lacks refuses the unit that names it. A colored pattern's source is
the lattice picture times the alpha multiplier. An uncolored one keeps only the lattice picture's alpha `A`: its source is the
tint's straight color with the alpha `A ta a`, premultiplied; the tile's own colors are evaluated, taking part in blends and group
alphas, and discarded.

**What draws nothing (PT10).** The one predicate `gshscene_pattern_notice`, which `gshscene_paint_notice` and
`gshscene_stroke_notice` call, gives `MAP_NOT_INVERTIBLE` exactly when some map of the chain (`T`, `I_1` to `I_k`, `M`, `G`, and
for an item in a tile the item map and the map of every enclosing pattern) has a 2x2 part of exactly zero determinant, decided by
`gshgeom_orient2d` on that map's own doubles: no composition is formed, because invertible factors can compose to zero by
underflow. Then `PATTERN_DEGENERATE` when `w` or `h` is 0, or a step is 0 on an axis that repeats. An empty tile draws nothing and
is no notice. Both are notices, which never fail a render.

**Nesting, depth and what a tile reads (PT11, PT12).** A pattern inside a tile is evaluated per outer copy: its chain gets the
outer copy's translation, so its lattice is anchored in the copy, and an outer step that is not a multiple of the inner one shows.
A pattern's picture depth is its tile's, which a list that names it counts as it counts an instance's picture, so a chain of
nested patterns is bounded by `max_picture_depth` where a list is frozen into a picture, at the intern of the pattern, and in a
retained scene's validation. A pattern adds no outset: a fill's or stroke's bounds and damage are its own. The retained scene diffs a
node's paint by handle, so a changed pattern or tile damages the nodes that paint with it and nothing else, and a changed
foreground or palette damages the fills whose tile or tint reads it, through instances, masks and nested patterns.

**A tile that draws past its cell (PT15).** `overflow` 1 is SVG 2's `overflow="visible"` on a `<pattern>`: the tile is drawn unclipped at
every lattice position, the copies composited in lattice order, later over earlier, and what is painted is still limited to the fill that uses
the pattern. Which copies reach a pixel is decided by the pattern's *extent*, the cell widened to the box of everything the tile paints, found
once when the pattern is interned from each fill's region, each stroke's region outset by its pen and each projective item's image of its
polygon, and each filtered group's filter region, under the maps of the instances that hold them. A filter paints only inside its region
(Filter Effects 1's filter region; D-FL3, FL20), however far a blur, an offset, a tile or a flood would take its source, so an `EXPLICIT`
region, taken in the space of the group's items (D-FL2) and put through the instances' maps, bounds all that the filter paints, and the content
of the group is in the box by its own units. Clips and masks are ignored (a box too large costs copies, never pixels); a stroke with a device
width, a hatch, a filter whose region is `AUTO` (the sink derives it from the content and the primitives' reach, and a flood or a tile fills all of
it) and a bound the maps cannot take have no known extent, and the unit is then drawn clipped and reported `APPROXIMATED`, `PATTERN_OVERFLOW`, as it is for a sink without
`CAP_PATTERN_OVERFLOW`. The field is in the hash and the dump only when 1, so a clipped pattern is the handle and the text it always was.
Resvg, Inkscape, Chrome and Firefox all clip the tile whatever the attribute says, so no oracle draws it; the definition is SVG 2's text and the
gates are references derived by hand.

**Sinks (PT13, PT14).** Without `CAP_PATTERN` the planning pass refuses a unit painted with a pattern, `PATTERN`, on every sink,
before the target is touched. With it, a unit in the tile that the caps refuse is reported with the chain extended by its index in
the tile, once and not once per copy, and refuses the unit painted with the pattern as well: a pattern with a missing part is not
the pattern. A sink that resamples a tile within a tolerance reports `PATTERN_RESAMPLED`. The sink's own limits, copies per
render and the lattice layer's size, are its resource limits, asserted against a hostile pattern (a step of `2^-64` under a full
target fill) and refused per unit, never silently.

The test sink writes `copies=<n>` after `pat=<id>` in the record of a pattern fill or stroke: the copies of the use that
`gshgeom_lattice_each` finds (the chain `T I_1 .. I_k M G` composed in one call) over the closed rectangle of the item's box in
whole pixels met with the clips in force and the extent, whatever the damage, so that a sink counts the same number from the same
list and target; `dump_sink.h` states the spelling of a count past the bound and of a lattice the enumeration refuses.

## Clip unions (normative; shapes story A3)

A union clip is the **set-theoretic union** of its members' regions, each member `{path or outline run, 2D map, fill rule}` under its
own map and rule (SVG 2 and CSS Masking `clip-path`, ISO 32000-1 text rendering modes 4 to 7). `clip_union.h` states the rules CU1 to
CU17 field by field; this section says why they are what they are.

**Why a resource.** A clip push names one resource and a retained group's clip is one pointer, so the union is a resource kind
(`CLIP_UNION`, 14): interned, immutable, hashed and counted like any other, and a clip push or a group's `clip` names it with no new
item field and no new node field. A union is a *region*, not a shape: nothing but a clip takes one, and unions do not nest (nested
clipping is intersection and union is associative). It holds an unordered set: members are stored sorted by `(resource hash, map hash,
rule)` with duplicates removed, so every order and repetition of the same members is one handle, one list hash, one diff. A union of
one member is recorded as the single clip of that member (the member's rule, the item's map after the member's), so a list has one
spelling for it and a sink never sees one. The item's own rule is stored as nonzero, so the argument that the members make
irrelevant does not split a handle.

**What the coverage is.** Exact area of the union in the pixel, quantized **once**: `min(255, floor(min(8192, sum a_i) / 32))` for members
that are provably disjoint, with `a_i` the member's own accumulated area reduced by its rule in units of 1/8192 pixel. `floor(a/32) +
floor(b/32)` is not `floor((a+b)/32)`: summing 8-bit coverages leaves a seam where two shapes share an edge (two half pixels compose to
3/4 where the union is whole), so no sink sums bytes and no front end lowers a union as an alpha mask. A member that overlaps itself inside
one pixel has the saturating-sum area AD-12 defines for one shape (the oracle's case 10 shows the difference from the exact area). A
fill folds the magnitude too, so a fill, a single clip and a union member are the floor of the level of their area either way the
contours are wound; a union of one member, recorded as the single clip, equals the union of it and an empty member.

**What "disjoint" is, and who decides.** `gshscene_clip_union_disjoint` is the one predicate and `gshscene_caps_disposition` calls it,
so every sink and the report agree. Members `i` and `j` are disjoint iff the **interiors** of their device boxes (`gshgeom_device_box`:
the lattice box of the device path the sink draws, formed without making it, by the generator `from_model` shares; Lemma CU15 in
shape-geometry's `device.h` proves the region lies in the closed box with no outset) do not meet. Touching is disjoint: the regions meet
in a null set and their areas add. The test never calls overlapping regions disjoint; it may call disjoint regions overlapping (two
diagonal circles, an L and a square in its notch), which is a refusal and never a wrong picture. The walk compares pairs `(i, j)` in
canonical order and stops at the first that fails, so there are at most `n (n - 1) / 2` comparisons, and an unprovable member (a box that
cannot be formed) is reported as `(i, i)`.

**Capabilities and reasons.** `CLIP_UNION` (bit 17) draws disjoint unions; `CLIP_UNION_GENERAL` (bit 18) draws any union; a sink that
claims `GENERAL` without `CLIP_UNION` breaks the caps contract and is `ERR_INTERNAL` at its first caps call, as every inconsistent set of
caps is. `CLIP_UNION` (41) and `UNION_OVERLAP` (42) are refusals per clip push, decided after the glyph-source refusal and before every
approximation; `second` is `i << 16 | j`. The test sink claims both caps and records a union's members (`m` lines, record bit 4);
`shape-cpu` claims both: the fast tier draws a union the predicate shows disjoint and the general tier any other. Nothing changes for a
front end between the two: it names members and nothing else.

**The general tier's value (CG2, CG3).** A sink that claims `CLIP_UNION_GENERAL` gives, for every pixel, the number below, which
is the fast tier's wherever the fast tier applies and the exact area of the union where members overlap. The members are partitioned
into **groups**, the connected components of the relation "the interiors of two members' device boxes meet" (the relation of the
predicate; every member of a union whose members are provably disjoint is a group of its own). The area of a pixel is the sum over the
groups, held at 8192, of the group's area: for a group of one member, its own area `a_i` (AD-12's number, above); for a group of two or
more, the **floor** of the exact area, in units of 1/8192 pixel, of the union of the group's members' regions in the pixel, each region
the points where the member's own rule holds at the member's own winding (nonzero, or odd), orientation irrelevant. The byte is
`min(255, floor(area / 32))`. Two things are fixed by this and not by taste. A member that overlaps itself inside one pixel keeps AD-12's
saturating-sum number when it is alone in its group, so the general tier equals the fast tier on every union the fast tier takes; in a
group its region is the exact one, because the exact area of a union is a statement about regions and the saturating sum is not. And a
region is the region of the polygon **as the scan converter cuts it**: every edge is cut at the pixel boundaries and each cut point is
rounded to the lattice (shape-cpu `render.h`, UC2), so a slanted edge is the polyline of the pieces that are deposited and not the
straight segment between its ends. The oracle (`tools/clip-union-oracle.py`) is exact rational arithmetic over those polylines and
commits its answers (`tests/clipunion_vectors.h`); a vector is committed only where the exact area of a group is a whole unit or
at least 2^-12 below the next one, which is the margin the sink's integer arithmetic keeps (its error is `(8 K + 2 E + 1) 2^-30` of a unit for `K` meetings, under 2^-12 up to 2^17).

**Limits.** `max_clip_members` (default 256, ceiling 1024, checked at the creation of the store); the count counted is the one given,
before duplicates are removed. A 3D map is `ERR_UNSUPPORTED`, and a run from outlines has the hull of its glyphs' device boxes.

**A glyph run from a font in a union (CU24).** A glyph run from a font is a member, and an inner clip of a member, like a path: its region
is the glyphs' outlines as a plain clip push of the run draws them, under the part's own rule and map. The run is spelled by its
resource's content hash, which has the face and the glyph ids in it, so a font member and the outlines of the same glyphs are two members
and two unions (an outlines run hashes its outlines). The entries the sink makes for a part are a run's own (the planning pass's
run-level ones, the render's per-glyph ones) with the chain of the clip push, and the part is named by the report entry's `member`:
0 for every entry that is not about a part of a union, else `(i + 1) << 16 | j`, `i` the member's canonical index and `j` 0 for the
member's own region or `k + 1` for its inner clip `k` (at most 1024 members and inner clips, so the value fits 32 bits). The report
sorts by chain, class, reason, `second` and then `member`, and hashes and dumps `member` only when it is nonzero (the class byte's high
bit and a trailing `u64`, ` member=N` in a line), so no report without a part is spelled differently from before. A sink without
`GLYPHS_FROM_FONT` refuses the push, `GLYPH_SOURCE`, naming the first font part; a part whose face is unbound refuses it,
`FACE_UNBOUND`, naming that part, and the block is skipped; the run's hint status entries name their part. The store cannot box a
font member (the glyph boxes are the provider's), so the member is unprovable, the predicate says `(i, i)`,
`gshscene_clip_union_member_box` is `ERR_LIMIT` for it, and a sink that draws only disjoint unions refuses the push (`UNION_OVERLAP`);
the general tier forms the box itself, as the hull of the lattice points of the flattened outlines it sweeps. A font run that is an
inner clip leaves the member's box as it is (CI3). Nothing in the area's definition (CG2, CG3) changes: a font part is a region, and
the group of a font member is made from its box as any member's is.

**A clipped member (CI1 to CI6).** A member may carry inner clips: `{resource, map, rule}` regions its own is intersected with, which is what an SVG `clipPath`
child with a `clip-path` of its own is (the child is drawn where its geometry and its clip both hold, and the clipPath is the union of its children so drawn). The union
of intersections cannot be said with the pieces the waist had: a union clip cannot nest (nested clipping is an intersection of whole regions, not of one member), and the
fast tier's sum of the members' own areas is not the area of a region that is an intersection. So the member is the unit that grows: it carries its inner clips (their maps place
them in the union's space, as the member's own does, and are not composed with it), the union is still an unordered set of members, and each member's inner clips are an unordered
set of their own, sorted by the same key and made distinct (the intersection of a region with itself is the region). A member without inner clips is spelled, hashed and counted as it was, and
a clipped member's hash sets the high bit of its rule byte and appends the inner count and the inner clips, so no old spelling changes. The members and the inner clips are counted together
against `max_clip_members`, because the sink's cost grows with both. Nothing that draws a union can ignore an inner clip and be right, so the capability is its own (`CLIP_UNION_INNER`,
which needs `CLIP_UNION_GENERAL`) and a sink without it is refused the union, `UNION_INNER`, by the planning pass with the first clipped member named. A clipped member is never provably disjoint
(its own area is not its region's): the predicate says so, naming it as an unprovable member. Its box is the meet of its parts' boxes, a bound a sink groups and sizes by. A union of one member
with inner clips stays a union item: the single-clip collapse is for a member that has none. The oracle (`tools/clip-union-oracle.py`, CI1 to CI5) computes the exact area of the intersection by the
same slab sweep, with closed forms for rectangles and exact algebra (inclusion and exclusion over `A n B`, `A n C`, `A n B n C`) as checks, and commits 93 cases for the sink; the
spelling of the hash is restated by a test from the text of the header.

## Hatches (normative; masks-images-patterns story H1)

A **hatch** is geometry, not a raster: families of parallel lines trimmed to a fill's region, dashed by one pattern that runs without
a restart along each whole line, and stroked. It is what a CAD drawing's hatch is (the DXF HATCH entity's pattern definition lines),
and the plot of one, the stroked path of a PDF or SVG writer, and the outline of a pixel sink are all the same pieces. A hatch resource
is resource kind 13, a fill names it with a paint of kind `HATCH` (6), and the rules are numbered HX1 to HX16: HX1 to HX3, HX9, HX14
and HX15 live in `hatch.h`; the geometry (the lines, the trim, the dashes, the stroke) is `shape-geometry`'s `hatch.h`, HX4 to HX12.
`tools/gen-scene-vectors.py` restates the hash and the dump of the resource and shares no code with the library.

**What the resource carries (HX1, HX2).** `{angle_unit, nesting, style, map, ink, families}`; a family is a pattern definition line
(`angle, origin, offset_along, offset_across, dashes`). Three things beyond a CAD line are decided here. The **ink** is in the resource
(a solid, foreground or palette paint, as a tint is in a pattern): a hatch is one drawing, a theme change re-resolves it, and a
writer can keep the geometry apart from the color. The **nesting** (`RULE`, `OUTER`, `IGNORE`) is DXF's group 75, kept in the resource
so a CAD round trip keeps the loops and the style and the lowering is the identity. The **elements are kept as given** and not merged,
so a file's elements come back as they went in. A family whose elements have no pen-down element or no length has no period and is
refused at record (the geometry would refuse it at render). The associativity flag, the source boundary objects, the pattern name and the
seed points are not the waist's: the `model` layer keeps them on its own nodes. The style is a stroke style of the store; a style with
dashes (a second dash source) or an alignment other than center (an open piece has no inside) is refused; its join, miter limit and
`degenerate` are carried and unused.

**The paint (HX3).** A hatch fill is composited as N7 with the hatch's covered region in place of the shape and the ink in place of
the paint, times the paint's alpha multiplier. The fill's own coverage is not multiplied in: the item's path (or run) gives the trim
region and nothing else, as a stroke's centerline gives its stroke's. A hatch paint on a stroke is unsupported at record, and on a
gradient stop or a tint it is invalid; a plane has no boundary to trim to. The hatch space reaches the target by `T I_1 .. I_k M H`.

**What draws nothing (HX9), and the bounds (HX15).** One predicate, `gshscene_hatch_notice`: a map of the chain with a linear part of
exactly zero determinant (each alone), then a style of width 0, then a family with an `offset_across` of 0 (that family draws nothing;
the others are drawn). A fill's coverage is the region of its stroked lines, so its bounds are the region's box outset as a stroke's
(`gshscene_hatch_bounds`, SK10 without a join) and not the region's own: a cap at a trimmed end and a butt end against a slanted
boundary reach outside it. The damage of a retained scene uses the same function.

**Sinks (S23).** Without `CAP_HATCH` the planning pass refuses a hatch fill, `HATCH`. With it the sink draws the hatch as defined or
exactly equivalently; a sink that strokes the pieces needs of the style what it needs of a stroke's (`gshscene_hatch_required`: the cap,
the width space, an anisotropic width, and a degenerate shape for a dot, never a join). The test sink writes `hatch=<id> lines=<n>
pieces=<hash>` after `rule=` and a record of the resource that states it, so that reading it back gives an equal hatch.

## Antialiasing of an item (normative; AA1 to AA6)

A fill and a stroke may ask for coverage that is whole or nothing instead of the area of the shape inside the pixel. It is the
`antialias` field of the item (`list.h`, a `GSHSCENE_Antialias`): `GSHSCENE_ANTIALIAS_AREA` (0, the default, N7's and SK5's
coverage) or `GSHSCENE_ANTIALIAS_NONE` (1). SVG's `shape-rendering: crispEdges` and `optimizeSpeed` are this mode; no other
front end of the family has a per-path switch for it. A retained scene's shape and stroke node carry the same field and emit it
on their item.

**Why it is the item's.** A group has no outline, so what "no antialiasing" would mean for it is only what it means for each
shape inside, and a group flag would be a second way to say that. A fill and a stroke of one path are two items and may differ
(a crisp outline on a smooth fill). A clip's edge is the sink's own (`GSHSCENE_CAP_CLIP_AA`, AD-12), and the items inside a
pattern's tile or a mask's picture are items and carry their own. A fill painted with a gradient, an image, a pattern or a hatch
takes the mode on the fill that carries the paint, and the paint is drawn through the coverage the rule gives; a hatch is a
fill whose coverage is its lines' strokes, so the lines are decided by the rule for strokes. The field is an enumeration, with a
value outside it `ERR_INVALID`, so that a later mode has a place.

**The rule (AA2, AA3).** Device space is the pixel grid in the sink's geometry unit, 1/64 of a pixel, and the pixel `(x, y)`
has the center `c = (64 x + 32, 64 y + 32)`, an integer pair. The shape is the directed contours of the item (the flattened
path or paths, every glyph of a run, the contours of the stroke's expansion that SK5 covers), each closed by the line from its last
point to its first; the winding numbers add. An edge from `p` to `q` *straddles* `c` when exactly one of `p.y <= c.y` and
`q.y <= c.y` holds, and then meets the line `y = c.y` at the rational `x_e = p.x + (c.y - p.y)(q.x - p.x)/(q.y - p.y)`; it
*counts* when `x_e > c.x`, as `+1` when `q.y > p.y` and `-1` otherwise. The winding `w(c)` is the sum of the counts; `c` is
inside when `w(c) != 0` (nonzero) or `w(c)` is odd (even-odd), and the pixel's coverage is the whole pixel inside and nothing
outside. That is the whole definition and it is exact: no tolerance, no rounding, and the same answer from every sink that
implements it.

The tie has two answers and the item says which (`GSHSCENE_ANTIALIAS_NONE`, `GSHSCENE_ANTIALIAS_NONE_TOP_LEFT`). The definition
above is the **top-left rule** (`NONE_TOP_LEFT`) because it is the question "is `c + (e, e^2)` inside?" for an infinitely small
`e > 0`: the point is moved right in `x` first and then down in `y`, so it is never on an edge or a vertex of integer coordinates.
A center on a non-horizontal edge is inside when the shape is on the right of the edge (a left edge) and outside when it is on the
left (a right edge); on a horizontal edge it is inside when the shape is below it (a top edge) and outside when it is above (a
bottom edge); at a vertex the same point decides, which is what makes the corners of a rectangle on the pixel grid follow the edges
they join. The **bottom-right rule** (`NONE`, the default) asks "is `c - (e, e^2)` inside?": an edge straddles `c` when exactly one
of `p.y < c.y` and `q.y < c.y` holds, and counts when `x_e >= c.x`; a center on a right or bottom edge is inside and one on a left
or top edge is outside. It is the default because the renderers an SVG is compared with, Skia, its descendants (resvg's tiny-skia,
a browser's `crispEdges`), decide it that way, while Cairo decides the top-left; the standards say nothing about a tie, and Blend2D
has no mode without antialiasing to ask (measured with a square whose edges pass through pixel centers: Cairo paints columns 10 to
19 of 10.5 to 20.5, Skia 11 to 20). Two shapes that share an edge neither overlap nor leave a gap at the centers on it, and a rectangle with whole-pixel
corners covers exactly its pixels. A stroke of an aligned style (SK5) decides its body, aligned part and clip each by the rule and
combines the three whole-or-nothing coverages as SK5 does, which is the union of the body with the aligned part met with the clip
(or with its complement).

**Then as any coverage (AA4).** The coverage the rule gives is the `k` of N7, and everything after it is unchanged: the product
with the clips in force, the paint, the opacity, the operator, the layer of a group, a soft mask. The stroke's expansion (width,
caps, joins, dashes, alignment) is the style's, and is the sink's own geometry; what the rule fixes is the decision at each center
given that geometry.

**What a sink says (AA5).** `GSHSCENE_CAP_ANTIALIAS_NONE` means the sink draws `NONE` as AA2 and AA3 say, and `GSHSCENE_CAP_ANTIALIAS_NONE_TOP_LEFT` that it draws `NONE_TOP_LEFT`, two bits because a sink may have one. A sink without the bit of an item's mode
draws the item antialiased, and the planning pass reports it `APPROXIMATED` with the reason `GSHSCENE_REASON_ANTIALIAS`; the item is
drawn, so a strict render does not fail on it. Among the planning pass's decisions it follows every refusal and comes first among
the approximations (the clip's, the blend space's, the gradient's, the image's). The test sink claims the capability, since it
records items by handle, and records the mode in its stream as ` aa=1` or ` aa=2` after the head of the item's record, only when it is not the
default.

**Spelling (AA6).** The default is spelled by nothing, so every list, scene and dump that has no such item is what it was before the
field existed. An item whose mode is not the default sets bit 7 of its kind byte in the hash and writes the mode as a `u8` right after
it, as a group's PDF fields set bit 7 of the composite byte; its dump line ends with ` aa=N`. `tools/gen-scene-vectors.py` states
both spellings independently and `tests/known_answers.h` is what it writes. The cross-target probe folds a list and a retained scene of
items of both modes, rendered by test sinks that do and do not claim the capability, into the stroke section's hash, which is why
`stroke-hash` and `stroke-count` in `tests/corpus/scene.hash` changed with it and no other pair did.

**Recording.** `gshscene_list_fill_antialias` and `gshscene_list_stroke_antialias` take the mode after the paint; the calls
without it are the same calls with `GSHSCENE_ANTIALIAS_AREA`, and so are the fixed-point recorders (fixed.h), which record the
default. A mode outside the enumeration is `ERR_INVALID`, decided with the other arguments' validity and before N1's limit. A fill of
the plane has no outline to test a center against: it covers every pixel the clips allow and records the mode all the same.

## Reserved

Refused with `ERR_UNSUPPORTED`: ProPhoto (D50: converting to it needs a chromatic adaptation), the parametric,
BT.1886, PQ and HLG transfers and ICC profiles, and gray-alpha images (a pinned layout value with no raster to carry it).
(The palette
paint is N14 below; the gradient paint and resource are G1 to G13; the image resource is IM1 to IM14 above; the mask
resource is MK1 to MK14 below; the pattern resource is PT1 to PT14 above; the hatch resource is HX1 to HX3 above.) A mask's transfer is PDF's function types 0, 2 and 3 on one level, and its coefficients are
MK3's four sets; any other function or weights are sampled or named by the front end and reported as approximated.

## What a scene means: paint, color and composition (normative)

This section is the contract with every sink (`shape-cpu` now, a GPU sink later). It is written so that two
independent implementations agree, and it is checked by an independent reference: `tools/composite-oracle.py`
implements it in exact rational arithmetic, `tools/gen-composite-vectors.py` commits its answers as
`tests/composite_vectors.h`, and `tests/ref_composite.h` is a deliberately simple double-precision evaluator
of a closed list that `tests/unit/test_composite.cpp` requires to agree with the oracle (bit for bit where
the values are dyadic and no space changes, within 1e-13 where a transfer function or a matrix is
evaluated). A sink's own test is measured against the same table.

**What is defined and what is not.** Everything below is stated in real arithmetic: every value is an exact
real number computed from the doubles given, with no rounding and no clamping unless the text says so. A
sink's finite precision, its coverage definition (AD-12: 8-bit exact area for `shape-cpu`) and its tolerance
(AD-18) are its own and are settled with the sink contract; what is fixed here is what the answer is, so a
sink's error can be measured. The scene converts one thing itself, a gradient's stops at draw time (G3), through
`math`'s `gmath_pow` in the one function every sink calls; every other conversion between spaces is the sink's, with
`math`, against the formulas below. `color`'s transfer functions are libm's `pow`, `exp` and `log`, which AD-22 forbids
in the shape family, and `check-libm` still judges this library.

**N1 Color space.** A space is `(primaries, transfer, gamma)`, held as `GSHSCENE_Color_Space` (`GCOL_*`
enums from `color`). The zero value is the target's space. Otherwise `primaries` is one of four gamuts, all
with the D65 white `(0.3127, 0.3290)` (CIE xy): sRGB `(0.64, 0.33) (0.30, 0.60) (0.15, 0.06)`; Adobe RGB
`(0.64, 0.33) (0.21, 0.71) (0.15, 0.06)`; Display P3 `(0.680, 0.320) (0.265, 0.690) (0.150, 0.060)`; BT.2020
`(0.708, 0.292) (0.170, 0.797) (0.131, 0.046)`; `transfer` is linear, sRGB or a plain gamma, and `gamma` is 0
except for the gamma transfer, where it is finite and in `[0.1, 10]`. These are `color`'s own table (a test
compares them), so every matrix below is exactly rational. `gshscene_color_space_from_info` maps a
`GCOL_Color_Info` that names one of these (and carries no ICC profile).

*The bound and the saturation (Corey, 2026-10-21; color-paint story P2's change log).* Every color component the
scene records is finite and of magnitude at most `2^16` (`GSHSCENE_COLOR_COMPONENT_MAX`): the `r, g, b` of a solid
paint (a fill's, a shape node's, a solid gradient stop's), of the foreground (a list's and an edit's) and of each
palette entry; an alpha is in `[0, 1]` already. Past it the record call is `ERR_LIMIT` (`gshscene_list_fill`,
`gshscene_edit_add` and `_set`, `gshscene_store_intern_gradient` with G14, `gshscene_list_set_foreground`,
`gshscene_edit_set_foreground`, `gshscene_store_intern_palette`, `gshscene_color_check`), decided after every check
that makes the call `ERR_INVALID` or `ERR_UNSUPPORTED`, as G14's are. Every value computed from them is **saturated**,
`sat(x) = min(max(x, -2^64), 2^64)` (`GSHSCENE_COLOR_SATURATION`), at exactly these points, each component on its own:
N2's decode and encode results within a conversion; N3's matrix result `M_B^-1 M_A v` (the product as one, however an
implementation forms it); every **un-premultiply** `C / A` (N3's premultiplied conversion, G4's flag 1, B2's `Cs` and
`Cb`, and a sink's store to a straight target); each component of a blend mode's mixing function `B(Cb, Cs)` before it
is weighted (B9); and N5's result, so every fill, every group composite (`PLUS` and the blend modes included) at every
depth, and the decode of a float texel of an image (IP4), which is saturated as it is read.
The saturation is part of the definition, not a sink's choice: the oracles, the scene's conversion (G3) and every sink
apply it at the same points, so a value past `2^64` has one meaning on every sink. Content near `[0, 1]` does not reach
it: one conversion of a component of magnitude at most 1 is at most `2.33^10 < 2^13` (a matrix, then a gamma-0.1
encode); a component above about 1.6 does, through a gamma-10 decode and a gamma-0.1 encode (the 100th power), as do
long chains of conversions and accumulations under `PLUS`. Every committed hash and golden is the same with it.

Why every value stays finite. Call a value *bounded* when its magnitude is at most `2^64`. A recorded component,
alpha, opacity, coverage, clip and N4 factor is bounded, every saturated value is bounded, and the root layer starts
at what the target holds (finite; at most about `2^128` in a float target). Each step takes bounded values (and the
root's) to a finite result, which the next saturation makes bounded again:

| Step | Worst magnitude before its saturation |
| --- | --- |
| decode: gamma `g <= 10`, `sign(x) abs(x)^g`; sRGB `((x + 0.055) / 1.055)^2.4` or `x / 12.92` | `(2^64)^10 = 2^640`; `2^154`; below `2^64` |
| matrix: a row of `M_B^-1 M_A` sums to at most 2.33 in magnitude (formed through XYZ: 1.09 then 5.28) | `2^66` (`2^67`) |
| encode: `sign(y) abs(y)^(1/g)`, `1/g <= 10`; sRGB `1.055 y^(1/2.4) - 0.055` or `12.92 y` | `2^640`; `2^27`; `2^68` |
| un-premultiply `C / A`, `A` in `(0, 1]` (the root's: finite) | unbounded as `A` goes to 0: see below |
| premultiply, alpha times alpha, opacity, coverage: a factor in `[0, 1]` | bounded stays bounded |
| N4 `Fa Cs + Fb Cd`, `PLUS`'s `Cs + Cd`, N5 `(1 - m) D + m op`: factors in `[0, 1]`, `D` at most the root's | `2^130` |
| G4: an interpolation of bounded interpolants by a fraction in `[0, 1]` | bounded (a convex combination) |
| B7: a separable mode's polynomial on bounded `Cb`, `Cs` (soft-light's `16 Cb^3` is the largest) | `2^196` |
| B7: dodge's `Cb / (1 - Cs)`, burn's `(1 - Cb) / Cs` | unbounded in the reals: taken as `sign 2^66` past it (B9) |
| B8: `Lum`, `Sat`, `SetSat`, `SetLum`'s shift, ClipColor's two steps | `2^64`, `2^65`, `2^65`, `2^67`, below `2^140` |
| B2: `cs (1 - Ab) + cb (1 - As) + As Ab sat(B)`, every factor in `[0, 1]` | `3 * 2^64` |

So the worst step is a power, `2^640`, far below the largest double (just under `2^1024`). What made a bound on the
recorded values alone useless is that conversions chain: a gamma-10 decode followed by a gamma-0.1 encode is the
100th power, and nested groups and `PLUS` compound further. Saturating after each step means a power's argument is
always bounded, so no power is ever taken of an unsaturated power and no comparison of logarithms is needed: a sink
evaluates each step in doubles and clamps its double result. The one step whose exact value is unbounded is the
un-premultiply, and it is evaluated without forming it: when `|C| >= 2^64 |A|` the result is `sign(C / A) 2^64` and
nothing is divided (`2^64 |A|` is exact, a power-of-two scaling); otherwise `|C / A| < 2^64`. So no step forms an
infinity, and no NaN can arise. `2^16` is not what finiteness needs (`2^64` at record would do): it keeps every
recorded value `2^48` below the saturation, so that only a transfer's power, a matrix or an accumulation reaches it.

**N2 Transfer.** `decode` takes an encoded component to linear light, `encode` is its inverse, on real values
of any sign. Linear: the identity. sRGB: for `x >= 0` decode `x / 12.92` for `x <= 0.04045`, else
`((x + 0.055) / 1.055)^2.4`; for `y >= 0` encode `12.92 y` for `y <= 0.0031308`, else `1.055 y^(1/2.4) - 0.055`;
below zero both are odd, `f(-v) = -f(v)`, as in CSS Color 4 and in `color`. Gamma `g`: decode `sign(x) |x|^g`, encode `sign(y) |y|^(1/g)`. A test compares these with
`color`'s evaluator on a grid, below zero included. Within a conversion each decode and each encode is saturated (N1).

**N3 Conversion.** For a gamut with primaries `c = r, g, b` and white `W`, let `X_c = x_c / y_c`, `Y_c = 1`,
`Z_c = (1 - x_c - y_c) / y_c`; solve `[X_r X_g X_b; 1 1 1; Z_r Z_g Z_b] S = W` and let the matrix `M` from linear
RGB to XYZ have the columns `S_c (X_c, 1, Z_c)`. A straight color `(r, g, b)` goes from space `A` to space `B`
as `encode_B(M_B^-1 M_A decode_A(r, g, b))`, saturated after each of the three (N1:
`sat(encode_B(sat(M_B^-1 M_A sat(decode_A(r, g, b)))))`, the middle one only when the gamuts differ); it is
untouched (exactly, not recomputed) when the spaces are the same, and when only the transfers differ the two matrices
cancel and are not applied. Alpha is never converted. A premultiplied value `(R, G, B, A)` is converted by
un-premultiplying (`c = sat(C / A)`, evaluated as N1 says; for `A = 0` the result is `(0, 0, 0, 0)`), converting the
straight color, and premultiplying again.

**N4 Composite operators.** On premultiplied values, source `S = (Cs, As)` and backdrop `D = (Cd, Ad)`,
`op(S, D) = (Fa Cs + Fb Cd, Fa As + Fb Ad)` with `(Fa, Fb)`: `CLEAR (0, 0)`, `SRC (1, 0)`, `DEST (0, 1)`,
`SRC_OVER (1, 1-As)`, `DEST_OVER (1-Ad, 1)`, `SRC_IN (Ad, 0)`, `DEST_IN (0, As)`, `SRC_OUT (1-Ad, 0)`,
`DEST_OUT (0, 1-As)`, `SRC_ATOP (Ad, 1-As)`, `DEST_ATOP (1-Ad, As)`, `XOR (1-Ad, 1-As)`; and `PLUS`, which is
`min(1, Cs + Cd)` for each color channel and `min(1, As + Ad)` (nothing below is clamped, and `PLUS` clamps
from above only). An operator is **bounded** if `op(0, D) = D` for every `D` (`DEST`, `SRC_OVER`,
`DEST_OVER`, `DEST_OUT`, `SRC_ATOP`, `XOR`, `PLUS`) and **unbounded** otherwise (`CLEAR`, `SRC`, `SRC_IN`,
`DEST_IN`, `SRC_OUT`, `DEST_ATOP`: they change the backdrop where the source is empty). The values 13 to 27 are the
blend modes, B1 to B14 below; each is bounded.

**N5 The primitive.** `apply(D, S, m, op) = sat((1 - m) D + m op(S, D))`, componentwise on premultiplied values, for a
coverage `m` in `[0, 1]`, saturated (N1). Everything composited is one `apply`, so every layer value is bounded.

**N6 Layers and the root.** Compositing happens in a layer: a premultiplied value per device pixel in a blend
space. The root layer is the target: its blend space is the target's and its initial value is what the target
held. A group has a layer of its own that starts as `(0, 0, 0, 0)` in the group's blend space, which is its
`blend_space` if nonzero and else the blend space of the group that encloses it. The items between a group's
push and pop are applied to its layer; at its pop it is composited onto the enclosing layer (N8).

**N7 Fill.** A fill is applied to the layer of the group it is in. Its source is the paint's straight color
`(r, g, b, a)` converted (N3) from the paint's space (the target's if zero) to the layer's blend space and
premultiplied, `S = (a c, a)`. Its coverage is `k c_clip`: `k` in `[0, 1]` is the coverage of the path or glyph
run under its map by its fill rule (the sink's own definition, here an input) and `c_clip` the product of the
clips in force (N9). Its operator is `SRC_OVER`, so `apply` gives `L (1 - m As) + m S`.

**N8 Group composite.** At the pop of a group with opacity `o`, operator `op`, layer `G` in space `Bg`, onto the
enclosing layer `P` in space `Bp`: `S = o convert(G, Bg -> Bp)` (premultiplied; scaling and converting commute) and
`P' = apply(P, S, m, op)` (the conversion and the `apply` saturated, N1), where `m` is the product of the clips that
were in force in the enclosing group when the group was pushed (1 if none). If `op` is unbounded the group affects
every pixel with `m > 0`, including those where `G` is empty.

**N9 Clip.** A clip push contributes the coverage `c` of its region (a path or glyph run under its map by its
rule, again the sink's coverage). The clips in force are those pushed and not popped within the same group (the
root counts as one); a group push does not take the clips outside it into its own layer, they multiply once, at
its composite (N8). A clip around fills multiplies each fill's coverage (AD-12: it "multiplies the coverage of
what it clips"), so two overlapping fills under a partial clip are each weighted by it; put the content in a
group where a clip must weigh a result once. The two differ only at a pixel of partial clip coverage, and the
committed vectors show them side by side.

**N10 The foreground.** The foreground is a color (straight doubles and a space) that belongs to a version
(`gshscene_edit_set_foreground`, `gshscene_version_foreground`) and to a list (`gshscene_list_set_foreground`); the
list a version emits carries the version's. A `GSHSCENE_PAINT_FOREGROUND` paint is the foreground with its alpha
multiplied by the paint's: straight `(fr, fg, fb, fa a)` in the foreground's space. Its own `r, g, b` are zero and
its space is zero (one spelling). The default is opaque black in the target's space. It is `currentColor`, never
baked into a fill, so an icon drawn in ten colors is one picture; a picture's `FOREGROUND` fills resolve against the
foreground of the list that draws it, and a picture itself holds the default.

**N11 Order.** The units of a sequence are its fills, instances, group blocks and clip blocks (push to matching
pop); a sequence is the items directly inside the root, a group or a clip block. A unit's key is the layer and
depth of its first item. The sequence is painted in the order its context gives, the context being that of the
group that encloses the sequence (the root's is flat; a clip block has the context of the sequence it is in; a
picture's own top level is flat). Flat: declared order, keys ignored. Overlay: ascending layer, equal layers in
declared order, so no tie is recorded. Depth: descending depth (the farther unit first, so the nearer is on top);
two units are tied when their depths are equal as real numbers (`-0` equals `0`); a tie is broken by ascending
layer, then by ascending instance path (`gshscene_instance_path_compare`; siblings' paths differ in the last element,
the node ID; a recorded list has no paths and declared order stands in), and every pair of adjacent tied units is
recorded with the depth and what broke it (`LAYER`, `PATH`, `DECLARED`). AD-10's "when declared order and computed depth
disagree, the scene's declaration wins" is read as: the context is declared, so depth never reorders a group that
did not declare depth, nor across a nesting boundary (a nested group, clip block or picture is one unit of its
parent's sequence). Depth is a declared per-node number while 3D maps are refused; when a 3D map exists the depth is
computed from it by an exact predicate and this is its 2D special case (a Deferred row says so).

**N12 Where the order is made.** `gshscene_list_close` puts a recorded list in paint order (it permutes the units of
every sequence, rewrites the items and records the ties), so the list a sink sees is in paint order and a sink never
sorts. A version emits its list in paint order directly: the one walk orders the children of a group by its context,
hidden children taking no part, and a group that sits in a non-flat sequence is emitted as a group push so that it stays
one unit of that sequence and carries its own context. The two lists are equal (`gshscene_list_equal`) for the same
drawing. The ties are an annotation for a report: they are in the dump and in neither the hash nor the equality.

**N13 Damage.** An occurrence of a group whose operator is unbounded that lies in a damaged subtree makes the damage
unbounded (a sink redraws the whole target); a changed foreground damages the occurrences of the shapes that paint with
it and nothing else; a changed palette (N14) damages the occurrences of the shapes that paint from it and nothing
else; a change of anything else a node carries damages its subtree, as before.

**N14 Palette** (story 14c; AD-23's palette index). A **palette** is a resource: a table of colors, each a straight
color and a space as a foreground is. A version and a list carry a **palette parameter**, a palette handle or none,
beside the foreground; a version's list carries its version's; a picture has none (its palette paints resolve against
the list that draws it). A `PALETTE` paint names an **entry** in `[0, 0xFFFE]` with an alpha multiplier `a`: it is
the entry's color `(pr, pg, pb, pa)` with its alpha multiplied, straight `(pr, pg, pb, pa * a)` in the entry's
space; its `r, g, b` are zero and its space is zero (one spelling). `0xFFFF`, which a font uses for the foreground,
is never an entry: the float-free paint lowers it to `FOREGROUND`. An entry the palette in force does not have (no
palette, or an entry at or past its count) is **missing**: the fill is **refused by the planning pass**, reason
`PALETTE_ENTRY`, on every sink, and is never drawn in another color (transparent, the foreground or a default would
each be a color the author did not state). The one resolution is `gshscene_paint_resolve`, and the one disposition
(`gshscene_caps_disposition`) takes the palette, so a writer, a GPU sink and shape-cpu refuse the same fills. A
palette change is a new parameter, never a re-lowering (AD-23): a theme picks another handle.

**Not decided here.** The other color spaces, the depth predicate for 3D maps, and the merge of adds to one parent. Masks (MK1 to MK14) are defined here but no sink composites one yet: how a sink evaluates a mask per pixel, its cost, and the
rounding of a GPU's evaluation against the reference are the sinks' to state; the mask-border property of CSS is refused.

## Strokes (normative; strokes story S1)

A stroke is a **centerline** (a path or a glyph run) plus an explicit **style**, an interned resource, and a paint
(Corey, 2026-10-21: no mode flag; the waist carries the centerline and the style, and `shape-geometry` holds the one
normative expansion into the region a stroke covers). Every difference between the formats that stroke is a field of
the style with a stated default; a front end sets each field to match its format. In real arithmetic, as N1 to N14.
`stroke.h` has the same text; tests, plants and `tools/gen-scene-vectors.py` cite the rules by number.

**SK1 The style.** `{width, width_space, join, miter_limit, cap, degenerate, dashes, dash_offset, dash_scope,
alignment, alignment_rule, width_profile}`, with pinned values (they are hashed): width space `LOCAL 0`, `DEVICE 1`;
join `MITER 0`, `ROUND 1`, `BEVEL 2` (PDF's `j`, so its lowering is the identity), `MITER_CLIP 3`, `ARCS 4`; cap `BUTT
0`, `ROUND 1`, `SQUARE 2` (PDF's `J`); degenerate subpath `DRAW 0` (SVG 2's shape, its square along SVG 2's effective tangent there, the direction of the nearest segment with extent, and along local `+x` only when the whole path has zero length), `OMIT 1`; dash
scope `PER_SUBPATH 0` (SVG 2), `PATH 1`; alignment `CENTER 0`, `INSIDE 1`, `OUTSIDE 2`; the alignment rule a
`GSHGEOM_Fill_Rule` (nonzero by default, D10). `gshscene_stroke_style_init` writes the defaults: width 1, local, miter,
miter limit 4 (SVG's), butt, draw, no dashes, offset 0, per subpath, center, nonzero, no width profile. A zero-filled
style is not valid (its miter limit 0 is out of range). The miter limit is the ratio of the miter's length to the
width, `1 / sin(θ / 2)`; past it (strictly greater) a miter becomes a bevel, and a miter-clip or arcs join is clipped at
`miter_limit * width / 2` from the vertex (SVG 2; `shape-geometry` states it in full). The enumerations' names
(`GSHSCENE_STROKE_JOIN_MITER`, ...) keep the `STROKE_` infix so that a cap is never read as a capability flag.

**SK2 Validity and bounds.** On the style as given: a non-finite double, an enumeration out of range, a negative
width or dashes counted but not given are `ERR_INVALID`; a width profile that is not a width profile resource of this store is `ERR_INVALID`;
then `ERR_LIMIT`, decided after every other check: the width 0 or of magnitude in `[2^-64, 2^64]` (G14's band); the
miter limit in `[1, 2^16]`; each dash (by magnitude, so a negative one too) and the offset 0 or of magnitude in
`[2^-64, 2^64]`; at most `min(max_resource_elements, 65535)` dashes after an odd array is doubled. The bounds are met
on the style as given, before SK3 resets a field. Model units range too widely for a `2^16` bound (a scene in microns),
the band is the one gradients already keep finite, and `2^16 * 2^64` keeps a miter's tip far below `shape-geometry`'s
`2^100` coordinate limit; a source miter limit above `2^16` is lowered with a stated loss (joins sharper than about
`2^-15` rad bevel).

**SK3 Canonical form.** The store interns the canonical form, and the hash, the dump, equality and the accessor see
only it, so equal drawings are one handle and one hash. (a) Dashes (D5): an array with a negative length, or whose
lengths are all zero, is no dashes (solid); an odd array is repeated once. (b) A field that does not apply takes its
default: with no dashes the offset 0 and the scope per subpath; with a join other than miter, miter-clip and arcs the
miter limit 4; with center alignment the rule nonzero; with a butt cap the degenerate rule draw (a degenerate subpath draws nothing under a butt cap either way, so omit and draw are one style there). (c) Nothing else is rewritten: the offset is kept as given (not
reduced modulo the period, which is the dash arithmetic's) and width 0 is kept (SK8). The canonical form is where D5's
meaning becomes one spelling: if the store kept the arrays as given, a writer, a cache keyed by hash and the diff would
all see two strokes where the drawing has one.

**SK4 The stroke item.** `gshscene_list_stroke(list, centerline, style, map, paint, layer, depth)` records
`GSHSCENE_ITEM_STROKE` (7): a centerline that is a path or a glyph run of the list's store (a 3D path, or a run whose
outline is one, is `ERR_UNSUPPORTED`: the stroke is planar, and a 3D map likewise, as 3D node maps are); a style of the
list's store; a map and a paint as a fill's (any paint kind, N1's bound, the palette and gradient rules unchanged); a
layer and a depth. The item's `fill_rule` is nonzero and its `group` zero (the alignment rule is the style's), and its
`style` names the style (NULL on every other kind). The list holds a reference on the centerline and on the style. A
stroke is one unit of its sequence (N11) and one element of a knockout group (T3), because its region is one union.

**SK5 What a stroke draws.** N7 with the stroke's covered region `R` in place of the shape: `apply(L, S, k * c,
SRC_OVER)` with `k` the coverage of `R` (exact area for a raster sink, AD-12) and `S` the paint as N7, N10, N14 and
G12 give it. `R` is defined once, by `shape-geometry`: the body within half the width of the centerline with joins and
caps; a local width built in the centerline's model space and then mapped; a device width built in target space around
the mapped centerline (a pixel kind's pixels; on a stream the CSS reference pixel, 1/96 inch, in the target's stated
unit, `gshscene_stroke_pixel_size`, so a hairline means one pixel on a raster and in a PDF alike); dashes cut before
the body; inside and outside alignment a centered stroke of twice the width clipped to the centerline's fill region
under the alignment rule, or to its complement, closed subpaths only; one union over the item. Orientation is AD-6's,
stated by `shape-geometry` and never here.

**The coverage of an aligned stroke is the area of one region.** For a stroke with an aligned part, `R` is `R_o U (R_c & F)`:
the body of the open subpaths and dashes, and the centered stroke of the closed subpaths clipped to the fill region `F`
(or, outside, to its complement). `k` is the area of that region in the pixel. A sink that computes areas computes this
one (`shape-cpu` does, in a pixel where more than one of the three parts has an edge). A sink that holds only the three
coverages `k_b`, `k_a` and `c' = c` (inside) or `1 - c` (outside), as fractions, may compose them as the union of three
independent regions, `k = k_b + k_a c' - k_b k_a c'`; that is an approximation, with its error stated: it lies between
the region's own bounds, `max(k_b, k_a c')` and `min(1, k_b + k_a c')`, and differs from the area by at most
`min(k_b, t) (1 - max(k_b, t))` with `t = k_a c'`, a quarter of a pixel at the worst, and exactly zero wherever at most one
of the three has an edge in the pixel (the others are 0 or 1). It is wrong by most for a thin aligned stroke, whose band
and the fill's edge lie in every pixel along the path (a band `[0.1, 0.5]` against a fill `x < 0.3` is 0.2 of the pixel by
area and 0.12 by the formula).

**SK6 Paint.** A stroke's paint is sampled in the item's local space for both width spaces: G6's chain unchanged. A
front end that wants SVG's `objectBoundingBox` on a stroke folds the geometry's box (without the stroke, as SVG says)
into `G`, as it does for a fill.

**SK7 A glyph run as centerline.** A stroke of a run always takes the general, unhinted route: the planning pass does
not route it, writes no `HINT_STATUS` for it and never refuses it for hinting (a `FONT_STRICT` run included). A run from
a font needs `GLYPHS_FROM_FONT`, as a fill does. The rules ST1 to ST7 below elaborate it.

**ST1 The centerline of a run.** `gshscene_glyph_run_centerline` makes the 2D path `P` of the run's model space that
every sink strokes. For glyph `i` in order, with `G_i` its model map (a font run: `translate(x_i, y_i)` composed with the
design-to-model scale `size / upem`, y flipped, which is `gshscene_glyph_map` with the identity as the item's map; an
outlines run: `translate(x_i, y_i)`) and `O_i` its outline (a font run's from the provider's `glyph_outline`, the general
route, in 26.6 design units; an outlines run's own path), every element of `O_i` in order, each point mapped by
`gshgeom_map_apply_point` and each weight kept, is appended to `P` with its subpath structure and closes unchanged. `P` is
**defined** by this construction, as doubles in this order, because the expansion's bits are a function of them (SG18): a
sink that formed the run's path another way (mapped the matrix, or expanded in design units under a scaled width) would
get outlines that differ in their last bits, and the sinks' hashes could never agree. A glyph with no outline adds
nothing. A glyph the provider cannot give, or whose map or mapped point is past `GSHGEOM_COORD_LIMIT`, adds nothing, whole
and not in part, and has a per-glyph note exactly as a fill's glyph does (`GLYPH_UNAVAILABLE`, `RESOURCE_LIMIT`); the
rest of the run is stroked. A path past the geometry limits is `ERR_LIMIT`: the run is one region and is never stroked in
part. A 3D outline is `ERR_UNSUPPORTED`; an unbound face is `ERR_INVALID` (the plan refuses the stroke first).

**ST2 One union across the run.** The region of a stroke of a run is the expansion's region of `P` under the item's
style and map, one union over the item: glyphs that overlap, touch or are kerned into each other do not darken a
translucent stroke where they cross, and no join is made between glyphs. This is SVG 2's rule for text (a chunk is
"filled and stroked as if it were a single path", 11.9) and Canvas's (`strokeText` traces the glyphs' shapes in one stroke
operation, whose overlapping parts are treated as their union). A front end that wants a stroke for each glyph emits a
run for each glyph; one SVG text chunk is one run. Local width is built in the run's model space, so a non-uniform map is
the elliptical pen on text; dashes are measured along `P` and restart per contour or run along the whole path by
`dash_scope`; inside and outside alignment clip to the fill region of `P`'s closed subpaths under the style's rule.

**ST3 The general route only.** Stroking a run reads the provider's `glyph_outline` and `glyph_box` and nothing else: no
`gshscene_glyph_route`, no `glyph_device_path`, no hint context, no `HINT_*` entry, and no refusal for hinting. The run's
`hint_mode` and `hint_version` have no effect on `P`, on the plan's entries or on the pixels. The visible consequence is
that a hinted fill of the same run (grid-fitted by up to about half a pixel on a grid-aligned map at an integer ppem) and
its stroke can be off each other; a front end that wants a registered pair sets hint mode `NONE` on the run (SVG's
`geometricPrecision` is the same request).

**ST4 Color glyphs.** `P` is the outline of the glyph the run names. `COLR`, `CPAL`, `SVG` and bitmap tables are never
read by a stroke and the face's `COLOR` flag has no effect. A color glyph the font's lowering recorded is a list of fills
and clip pushes of one-glyph runs, so a stroke of one of those runs is a stroke of that layer's outline; a front end that
wants a color glyph stroked layer by layer records the strokes beside the fills.

**ST5 Planning.** A stroke of a run is planned in this order, after the refusals every item can have: an unbound face
(`FACE_UNBOUND`, decided without the route); a font run without `GLYPHS_FROM_FONT` (`GLYPH_SOURCE`); a sink without
`STROKE_RUNS` (`STROKE_CENTERLINE`); the style (`STROKE_STYLE`). A stroke that draws nothing (its notice) is refused for
none of the first three. So a stroke of a run is never drawn as nothing, and strict fails before the target is touched.

**ST6 Paint.** A solid or gradient paint is sampled in the item's local space, which for a run is the run's model space:
one gradient spans the run and does not restart per glyph. SVG's `objectBoundingBox` of text is relative to the entire
`text` element (11.2): a front end folds that box into the gradient's map, as it does for a fill.

**ST7 Fill and stroke order.** A text element's fill and stroke are two items on the same run resource in the order the
format gives, so a chunk is painted all its fills then all its strokes (or the reverse), never glyph by glyph (SVG 2, 11.9).
A front end that needs the pair composited as one wraps both in a group.

**SK8 Width 0 and hairlines.** Width 0 has no special meaning: the region is empty and nothing is drawn, and the
planning pass writes a `NOTICE`, reason `STROKE_ZERO_WIDTH`, as G10 does for a degenerate gradient. A hairline is device
width 1 (on a stream, one CSS pixel in its unit). No cap, flag or reason names a hairline: a sink whose native thin
line departs from exact area beyond its tolerance expands the stroke or reports `APPROXIMATED`, and a PDF writer that
writes `0 w` for it reports `APPROXIMATED`; neither fails strict.

**SK9 Not invertible.** A stroke draws nothing, with a `NOTICE`, reason `MAP_NOT_INVERTIBLE`, exactly when some map of
its chain (`T`, `I_1` to `I_k`, `M`, and `G` for a gradient paint) has a 2x2 linear part whose determinant is exactly
zero (G11's condition), **or the composed map does** (`gshgeom_map_compose_chain` of `T I_1 ... I_k M`, decided by
`gshgeom_stroke_map_invertible`): invertible factors can compose, by underflow, into a map of determinant exactly zero,
which `shape-geometry` meets as its SG15. A composed map that cannot be formed (an overflow) is not a notice but the
sink's resource limit, as a fill's is. Both width spaces. It never fails strict. One predicate, `gshscene_stroke_notice`, is the
planning pass's and every sink's: `MAP_NOT_INVERTIBLE`, then `STROKE_ZERO_WIDTH`, then `GRADIENT_DEGENERATE`. A stroke
that draws nothing requires no feature of a sink (SK11): it is never refused for its style.

**SK10 Bounds and damage.** A stroke occurrence's bounds are conservative, from the style alone: `h = width / 2 *
max(1, f_join, f_cap) * a` with `f_join` the miter limit for a miter (its tip is `1 / sin(θ / 2)` half widths from the
vertex, at most the limit), the miter limit plus one for miter-clip and arcs (a clipped corner is the limit's half
widths along the bisector and up to one across it, so `sqrt(L^2 + 1) <= L + 1` away: the limit alone would be passed
by a sharp clipped corner), and 1 otherwise; `f_cap` 3/2 for a square cap (above `sqrt 2`: a square cap's corner, and a degenerate subpath's square in any
orientation its effective tangent gives it, is at most `sqrt 2` half widths from its point); `a` 2
for inside and outside. A local width outsets the centerline's model box by `h` and maps it; a device width maps the
box and outsets it by `h` in target units. `h` is formed with its five roundings covered (scaled by `1 + 2^-50`) and
each outset rounded outward (TwoSum's error decides), so the bound is never below the real one; the corners' mapping is
a fill's. Dashes never enlarge it, and width 0 bounds nothing. `gshscene_stroke_bounds` is the one evaluation. N13 is
extended: a changed stroke node damages its bounds in both versions, and a changed foreground or palette damages the
strokes that paint with it; a stroke of a run from an unbound face is unbounded. `tests/unit/test_diff.cpp`'s oracle
restates where a stroke can reach from the geometry of its polyline (each segment's body, a miter's tip within its
limit, a miter-clip's clipped corners, discs for round joins and caps, a square cap's corners, a cap at any point for a
dashed stroke, twice the width inside and outside), sharing nothing with that function, and requires every pixel it
finds drawn differently to lie inside the damage.

**SK11 Sinks (S20).** A sink that draws strokes has bit `1 << 7` in its caps' `item_kinds`; without it a stroke is
refused, `ITEM_KIND`, as any kind is. `GSHSCENE_Sink_Caps.stroke_native` (carved from
`_reserved`) names one bit per feature the sink emits as a stroke: `JOIN_MITER`, `JOIN_ROUND`, `JOIN_BEVEL`,
`JOIN_MITER_CLIP`, `JOIN_ARCS`, `CAP_BUTT`, `CAP_ROUND`, `CAP_SQUARE`, `WIDTH_LOCAL`, `WIDTH_LOCAL_ANISOTROPIC` (a
local width under a map that is not a similarity: the elliptical pen), `WIDTH_DEVICE`, `DASH`, `DASH_PATH_SCOPE`,
`ALIGN`, `ALIGN_EVEN_ODD`, `DEGENERATE_DRAW`; `GSHSCENE_CAP_STROKE_EXPAND` (flag bit 12) says the sink can expand a
stroke exactly and draw it as a fill. The required features of a stroke (`gshscene_stroke_required`) are those its
canonical style uses: its join and its cap always, because whether the centerline has a vertex or an end is not
decided from the style; the width space, with `WIDTH_LOCAL_ANISOTROPIC` when the composed map's linear part is not a
uniform scale times an orthogonal matrix (`[a b; -b a]` or `[a b; b -a]`, compared exactly on the map
`gshgeom_map_compose_chain` forms, which every sink forms, so a sink and the plan agree bit for bit; a chain the
composer cannot form requires it, which is the conservative answer); `DASH` with dashes and `DASH_PATH_SCOPE` with
the path's scope; `ALIGN` off center and `ALIGN_EVEN_ODD` with an even-odd rule; `DEGENERATE_DRAW` for `DRAW` with a
round or square cap (with a butt cap SVG 2 draws nothing for a subpath of zero length, so draw and omit agree). A
stroke that draws nothing (SK8, SK9) requires nothing. `gshscene_caps_disposition`, which now takes the chain (the
enclosing instances' maps and the target's) because anisotropy is a property of it, decides after every other refusal
and before any approximation (an approximation returns first and would hide a refusal): every required feature native,
the stroke is drawn as a stroke; else, with `STROKE_EXPAND`, it is drawn with no entry (the sink expands that stroke
alone, and an exact expansion is what was asked, not an approximation); else it is `REFUSED`, reason `STROKE_STYLE`,
the missing features in the disposition's `detail` and the entry's `second`. A run from a font still needs
`GLYPHS_FROM_FONT`, and a gradient paint the gradient rules, before the style is decided.

A stroke whose centerline is a glyph run is drawn only by a sink that says so, `GSHSCENE_CAP_STROKE_RUNS` (flag bit 13):
the glyphs of a run are one region (SG13), which the sink must unite, and the sink strokes the path ST1 defines. Without
the flag the planning pass refuses the stroke, reason `STROKE_CENTERLINE` (30), after the refusals every item can have
(`FACE_UNBOUND`, `GLYPH_SOURCE`, the gradient and the palette) and before the style's, so that strict fails before the
target is touched and the stroke is never drawn as nothing. A stroke that draws nothing (its notice) is not refused for
what it would have drawn, as it requires no feature. All of the test sink's configurations claim the flag (a writer emits
`P` as a stroked path; a pen follows it); a GPU sink states it for itself.

`gshscene_resource_stroke_geometry` converts a style to `shape-geometry`'s parameters, field by field: every
enumeration is asserted equal at compile time (the libraries state them separately), the doubles are copied, `dashes`
points into the resource (valid while a handle is held), and the width profile is the profile resource's own stops (a style holds a reference to it). A sink and the test sink call it, so
that no sink restates the table.

**SK12 Hash and dump (the style).** Every format stays 1, and no existing hash or dump changes: no resource from before
strokes is a style. Resource kind 8, format 1: `u32` 1, `u32` 8, `f64` width, `u8` width space, `u8` join, `f64` miter
limit, `u8` cap, `u8` degenerate, `u8` alignment, `u8` alignment rule, `u8` dash scope, `f64` dash offset, `u64` the
dash count, `f64` each dash (canonical), `u64` the width profile's content hash (0 for none). The dump's payload is
`stroke width=<hex> space=N join=N miter=<hex> cap=N degenerate=N align=N rule=N scope=N offset=<hex> dashes=N
profile=<hash>` and a line `d <hex>` per dash. A style costs `GSHSCENE_BYTES_PER_DASH` (16) accounted bytes a dash.
`tools/gen-scene-vectors.py` restates the canonical form, the hash and the dump from this text alone. The **list item**:
`u8` 7, `u64` the centerline's content hash, `u64` the style's, `u64` the map's hash, the paint as a fill spells it,
`i32` layer, `f64` depth; its dump line `K res=<kind>:<hash> style=<hash> map=<hash> paint=N <r> <g> <b> <a>
space=<space> entry=E resource=<hash> layer=N depth=<hex>`. The **version node** (kind 4) is spelled as a shape with
`u64` the style's hash after the resource's, and its dump line is a shape's with `K` for `S` and ` style=<hash>` after
the resource.

**SK13 The retained scene.** `GSHSCENE_NODE_STROKE` (4): a centerline, a style, a map, a paint, a layer and a depth,
set by an edit like any node (an upsert by key as for a shape, so a re-lowering keeps its ID and an identical one
publishes nothing), emitted as one stroke item with its placement composed, visited, diffed and damaged (SK10). The
walk hands a stroke to the same leaf callback as a shape, which reads the kind.

**SK14 Fill and stroke of one element.** Two items, or two nodes: the fill, then the stroke, in the order the format's
paint order gives (SVG's `paint-order`; markers are items of their own). A front end that needs them composited as one
(an element's opacity) wraps them in a group, as now. Nothing new is defined: it is SVG's and PDF's semantics exactly.

## Linetypes (normative; LT1 to LT8)

A linetype is an interned resource: a name, an optional description and a list of elements, DXF's LTYPE table record as plain data. An
element is a dash (positive length, pen down), a space (positive length, pen up), a dot (zero length), or a text or shape carried
along the line (a string, the name of a text style or shape file, a scale, a rotation with its mode, and an offset).

- **LT1 Content.** Kinds and rotation modes have pinned values because they are hashed. Two linetypes of equal content are one handle.
- **LT2 Validity** is decided element by element, before any bound: the name is non-empty and free of control characters; at least one
  element is a dash; a dash or space has a positive length; a dot has none; a text or shape has non-empty text and style and a positive
  scale; an element of a kind that does not use a field has it zero or NULL. A rule that is broken is `INVALID`.
- **LT3 Bounds** come after validity: at most `min(max_resource_elements, 65535)` elements, strings of at most 255 bytes, values inside
  the stroke bands, a rotation within 2^40; a bound that is broken is `LIMIT`. Negative zero is positive zero everywhere.
- **LT4 A style names a linetype.** The style's own dash fields must then be empty, the dash offset zero and the scope the default. Read
  back, the style's dashes are the linetype's simple elements lowered by the DXF rule (a space before the first dash becomes the
  offset), so any sink that draws dashes draws the simple part with no knowledge of the resource.
- **LT5 Text and shapes** are the `GSHSCENE_STROKE_NATIVE_LINETYPE` feature. A style whose linetype carries one requires it.
- **LT6 Hash.** The linetype's handle enters the style's hash only when a style names one, so no earlier hash changes.
- **LT7 Expansion cannot draw text.** A sink that expands strokes still refuses a style that needs LINETYPE (`STROKE_STYLE`): an
  outline of the stroke has no place for glyphs. The simple elements are never refused for lack of the feature.
- **LT8 Copy.** A copy into another store carries the linetype and the style that names it, checked against the destination's limits.

## Width profiles (normative; SW1 to SW9)

A **width profile** is a resource of kind 15 (`"width-profile"`): `count` stops of `{position, factor}`, interned by `gshscene_store_intern_width_profile`
and read back by `gshscene_resource_width_profile`. A stroke style names one in its `width_profile` slot, and the width at a point of a
subpath is the style's `width` times the profile's factor at the point's position (`shape-geometry`'s design has SW1 to SW9, the
definition: the region is the union of the discs along the centerline, the factor linear between stops, constant outside them, a jump where two stops
share a position; the position is the arc length from the start of the subpath, in model units).

**Interning** decides in order: `ERR_INVALID` for a NULL, no stops, a non-finite, negative or decreasing value; `ERR_LIMIT` for more
stops than `min(max_resource_elements, 65535)` or a position or factor outside `0` or `[2^-64, 2^64]` (a factor at most `2^16`); `ERR_OOM`. A
`-0` is a `+0`, equal content is one handle, the hash is, after the two leading fields, `u64` the count and the `f64` position and
factor of each stop, the dump is `stops N` and a line `s <hex> <hex>` for each, and the accounted bytes are the base plus
`GSHSCENE_BYTES_PER_WIDTH_STOP` (16) for each stop.

**A style that names one** is checked as a stroke style is, with the profile a resource of this store (`ERR_INVALID` otherwise); any join, cap, dash array and
alignment goes with it (the geometry library's SW10 to SW13 define each). The style holds a reference to
the profile, and its hash already carries the profile's content hash. A **copy** into another store copies the profile first. **SK10's
bound** widens by the profile's largest factor, so that a box still covers what is drawn. **SK11** adds
`GSHSCENE_STROKE_NATIVE_WIDTH_PROFILE` (bit 16, `GSHSCENE_STROKE_NATIVE_ALL` now `0x1ffff`) to the features such a stroke requires: a sink that
cannot emit a variable-width stroke is not refused (it expands, `STROKE_EXPAND`) or is refused (`STROKE_STYLE`) as for any feature it
lacks. `shape-cpu` draws one by the expansion, which is the geometry library's.

## Blend modes (normative; color-paint story P3)

In real arithmetic, as N1 to N14. `Cb`, `Cs` are straight colors, `cb`, `cs` premultiplied, `Ab`, `As` alphas; per
channel unless the mode is non-separable. Each rule is cited by tests, plants, the oracle and the vectors.
`tools/composite-oracle.py` states them a second time in exact rationals, sharing no code with the library; its one
new irrational is soft-light's root, exact when its argument is the square of a rational and otherwise evaluated at 80
decimal digits (an error below 1e-70) and flagged inexact, as a transfer is. `tools/gen-composite-vectors.py` commits
a table of the mixing function alone (`kMix`: every branch of B7 and B8 on both sides of each threshold and at it,
out-of-range values, B9's poles and the corners at `+-2^64`) and cases of blending groups (every mode in four blend
spaces, at alphas 0, 1/2, 1 and a non-dyadic one, under coverage, opacity and clips, nested, at the root over a
non-opaque target, out of range and at B9's saturation) to `tests/composite_vectors.h`. A blend vector is **exact**
only where every step of the double evaluation is exact (STOP-2, Corey 2026-10-21): the generator walks S11's order of
operations (shape-cpu's `render.h`) on the exact values, carrying a bound on how far each double can be from them in
the standard model of rounding, so a non-separable mode (`Lum`'s constants are not doubles) and a root that is not of a
square are never exact. It refuses a sample whose bound passes an eighth of the tolerance (a cancellation at large
magnitude, such as screen's `2^64 + 1 - 2^64`, which no double evaluation in this order meets) or reaches a
discontinuity of B10 (dodge's and burn's poles, ClipColor's and SetSat's equal components), and says how many; the
corners at `+-2^64` are then asserted finite and saturated for every mode rather than equal. `tests/ref_composite.h`'s evaluator agrees: bit for bit where marked exact, within `1e-12` of
`max(1, |v|)` otherwise.

**B1 The operators.** `GSHSCENE_Composite` keeps 0 to 12 (N4) and gains, numbered as COLRv1's `CompositeMode`,
`SCREEN 13`, `OVERLAY 14`, `DARKEN 15`, `LIGHTEN 16`, `COLOR_DODGE 17`, `COLOR_BURN 18`, `HARD_LIGHT 19`,
`SOFT_LIGHT 20`, `DIFFERENCE 21`, `EXCLUSION 22`, `MULTIPLY 23` (the **separable** modes), and `HUE 24`,
`SATURATION 25`, `COLOR 26`, `LUMINOSITY 27` (the **non-separable** modes); `COUNT` is 28. A group push (`list.h`,
`fixed.h`'s `gshscene_list_group_push_fixed`) and a group node take any of the 28; 28 and above are `ERR_INVALID`.
`gshscene_composite_string` names them as W3C does (`"multiply"`, `"color-dodge"`, `"hue"`, ...). COLRv1's modes 13 to
27 are W3C's one to one (COLRv1 states that its modes are taken from W3C's, and restates no formula), so a COLRv1
lowering of them is the identity; COLRv1's `HSL_` prefix names W3C's non-separable functions, which are defined on RGB
triples through `Lum`, `Sat` and ClipColor, not through an HSL conversion.

**B2 The blend operator.** For a blend mode `X` with mixing function `B_X`, on premultiplied `S = (cs, As)` and
`D = (cb, Ab)`: `Cs = sat(cs / As)` and `Cb = sat(cb / Ab)` (N3's un-premultiply with N1's saturation; an alpha of 0
gives the color 0), and
`op_X(S, D) = (cs (1 - Ab) + cb (1 - As) + As Ab sat(B_X(Cb, Cs)),  As + Ab (1 - As))`.
Where `As Ab = 0` the third term is 0 and `B_X` is not evaluated. This is W3C's two steps multiplied out: its blending
step `Cs' = (1 - Ab) Cs + Ab B(Cb, Cs)` followed by its source-over `co = As Cs' + Ab Cb (1 - As)`, `Ao = As + Ab (1 -
As)`; with `cs = As Cs` and `cb = Ab Cb`, `co = As (1 - Ab) Cs + As Ab B + Ab Cb (1 - As) = cs (1 - Ab) + cb (1 - As) +
As Ab B`. `op_X` is used in N5's `apply(D, S, m, op_X) = sat((1 - m) D + m op_X(S, D))` unchanged, so a fill (never a
blend: N7's operator is `SRC_OVER`) and N8's group composite need no new rule.

**B3 Bounded.** Every blend mode is bounded (N4): `op_X(0, D) = D`, because `As = 0` leaves `cb`. N13's damage and
`gshscene_composite_is_unbounded` are unchanged for them (0). COLRv1 agrees.

**B4 Coverage and opacity.** For `k > 0`, `kS` has the same `Cs` as `S`, so `op_X(kS, D) = k op_X(S, D) + (1 - k) D`
(each term of B2 is linear in `(cs, As)` for a fixed `Cs`, and the `cb` term gives `(1 - k) cb`). So `apply(D, S, m,
op_X) = sat(op_X(m S, D))` for `m` in `[0, 1]`, and N8's opacity `o` scales `S` and leaves `Cs` alone: coverage and
opacity commute with blending, and a coverage-weighted blend of one item (Canvas's per-draw
`globalCompositeOperation`, CSS `mix-blend-mode` on one element) is exactly a group of one (D4). The oracle's
self-test checks it for every mode.

**B5 Where (STOP-1, Corey 2026-10-21).** At the pop of a group with a blend mode, `S = o convert(G, Bg -> Bp)` and
`P' = apply(P, S, m, op_X)`, all in `Bp`, the enclosing layer's blend space, as N8 does for every operator; the group's
own `blend_space` governs how its children composite with each other. This is PDF's model (an object blends in the
blending space of the group it is composited into) and CSS's (a stacking context blends into its parent). The formulas
apply to the RGB components of that space as they are (encoded or linear-light, any gamut); no conversion to HSL or
another representation is made. COLRv1 blends in linear light and CSS in sRGB-encoded values; each is a blend space
(AD-23) the front end chooses.

**B6 Isolation.** A group is by default an isolated group in W3C's sense: its layer starts at `(0, 0, 0, 0)` (N6), its
content composites within it, and the group as a whole is blended with its backdrop at its pop. (A non-isolated group,
and a knockout group, are T1 to T7 below: defined, and refused by every sink until it composites them.) COLRv1's `PaintComposite` lowers
to an outer group holding the backdrop's items, then an inner group with the mode holding the source's (COLRv1 renders
source and backdrop "into bitmaps" and composites them, which is that). Every CSS stacking context, and SVG 2's
`isolation`, lower to a group; an element that does not isolate gets no group, so its blending group composites onto
the layer holding everything painted before it.

**B7 Separable modes.** Exactly W3C's, each color channel on its own: `MULTIPLY` `Cb Cs`; `SCREEN` `Cb + Cs - Cb Cs`;
`OVERLAY` `HardLight(Cs, Cb)` (backdrop and source exchanged); `DARKEN` `min(Cb, Cs)`; `LIGHTEN` `max(Cb, Cs)`;
`COLOR_DODGE` `0` if `Cb = 0`, else `1` if `Cs = 1`, else `min(1, Cb / (1 - Cs))`; `COLOR_BURN` `1` if `Cb = 1`, else
`0` if `Cs = 0`, else `1 - min(1, (1 - Cb) / Cs)`; `HARD_LIGHT` `Multiply(Cb, 2 Cs)` if `Cs <= 1/2`, else `Screen(Cb, 2
Cs - 1)`; `SOFT_LIGHT` `Cb - (1 - 2 Cs) Cb (1 - Cb)` if `Cs <= 1/2`, else `Cb + (2 Cs - 1) (D(Cb) - Cb)`, with `D(Cb) =
((16 Cb - 12) Cb + 4) Cb` if `Cb <= 1/4`, else `sqrt(Cb)`; `DIFFERENCE` `|Cb - Cs|`; `EXCLUSION` `Cb + Cs - 2 Cb Cs`.
Every test (`=`, `<=`) is on the exact real values.

**B8 Non-separable modes.** Exactly W3C's, on the triple `C = (r, g, b)`: `Lum(C) = 3/10 r + 59/100 g + 11/100 b` (W3C's
`0.3, 0.59, 0.11` as the exact rationals; they sum to 1); `ClipColor(C)`: `L = Lum(C)`, `n = min(C)`, `x = max(C)`, all
three taken **on entry**; if `n < 0`, `C = L + (C - L) L / (L - n)`; then, with the same entry `x` and `L`, if `x > 1`,
`C = L + (C - L)(1 - L) / (x - L)` (W3C's pseudo-code read literally), each step only when the components are not all
equal (B10); `SetLum(C, l)`: `C + (l - Lum(C))`, then
ClipColor; `Sat(C) = max(C) - min(C)`; `SetSat(C, s)`: with `Cmax`, `Cmid`, `Cmin` the components holding the largest,
middle and smallest values on entry: if `Cmax > Cmin`, `Cmid = (Cmid - Cmin) s / (Cmax - Cmin)` and `Cmax = s`, else
`Cmid = Cmax = 0`; then `Cmin = 0`. `HUE` `SetLum(SetSat(Cs, Sat(Cb)), Lum(Cb))`; `SATURATION` `SetLum(SetSat(Cb,
Sat(Cs)), Lum(Cb))`; `COLOR` `SetLum(Cs, Lum(Cb))`; `LUMINOSITY` `SetLum(Cb, Lum(Cs))`.

*SetSat does not depend on how ties are named.* If two components are equal and called `Cmid` and `Cmax`, the formula
gives `Cmid = (Cmax - Cmin) s / (Cmax - Cmin) = s = Cmax`; if they are `Cmin` and `Cmid`, it gives `Cmid = 0 = Cmin`; if
all three are equal, every component is 0 either way. So both names get the same value, and any order that sorts the
components gives one answer; the oracle checks every order.

*ClipColor keeps `Lum`.* Each step maps `C` to `L + (C - L) k` for one real `k`, and `Lum` is linear with coefficients
summing to 1, so `Lum` of the result is `L + (L - L) k = L`: `Lum(SetLum(C, l)) = l` exactly, for every real input.

**B9 The saturation after `B`.** `sat` is applied to each component of `B_X(Cb, Cs)` before it is weighted (B2); it is
one point added to N1's list. With N1's other points every value of B2 is finite: its inputs are bounded by `2^64`, and
every intermediate of B7 and B8 is below `2^200` in magnitude (the table in N1; the worst is soft-light's `16 Cb^3 <=
2^196`). On the entry triple, ClipColor's quotient `(C - L) / (L - n)` lies in `[-1, 100/11]` and `(C - L) / (x - L)` in
`[-100/11, 1]`, because `L - n` and `x - L` are each at least `11/100 (x - n)`; when both steps apply (out of range
only), the second step's numerator is the first step's result, still below `2^70`, over `x - L >= 11/100`, so the result
is below `2^140`. The two quotients that are unbounded in the reals, dodge's `Cb / (1 - Cs)` and burn's `(1 - Cb) / Cs`,
are evaluated without forming them past the bound: when `|numerator| >= 2^66 |denominator|` the quotient is taken as
`sign 2^66`, and every later step (`min(1, .)`, `1 - .`, `sat`) then gives exactly what the real value gives (`2^66 |d|`
is a power-of-two scaling, so the comparison is exact). No infinity and no NaN can arise. The table's corners are
committed: every mode at `Cb, Cs` in `{-2^64, 0, 1, 2^64}`.

**B10 Out of range.** Components may be negative or above 1 (N1 bounds them by `2^16` at record and `2^64` after). B7
and B8 apply **literally to every real input**, and nothing is clamped to `[0, 1]` that W3C does not clamp.
Multiply, screen, overlay, hard-light, darken, lighten, difference and exclusion are polynomials, `min`, `max` or
`|.|`, defined everywhere. Color-dodge: with `Cb != 0` and `Cs != 1`, `q = Cb / (1 - Cs)` is a finite real of either
sign, and `min(1, q)` keeps a negative `q` (`Cs > 1` with `Cb > 0`, or `Cs < 1` with `Cb < 0`). Color-burn: with `Cb !=
1` and `Cs != 0`, `q = (1 - Cb) / Cs`, and `1 - min(1, q)` exceeds 1 when `q < 0`. Soft-light: the root is taken only
where `Cb > 1/4`, so its argument is always positive; no root of a negative arises anywhere, and `D`'s polynomial
covers every `Cb <= 1/4`, negatives included. ClipColor: `n <= L <= x` always (`Lum` is a convex combination), so `L - n
> 0` whenever `n < L`; in the one remaining case, `n < 0` with `n = L` (all three components equal `L`), `C - L = 0` and
the step leaves `C` unchanged, as it does for `x > 1` with `x = L`. This defines W3C's `0 / 0` form by the value of its
numerator's factor, the limit along the ray `C = L`. In the reals `n = L`, `x = L` and `n = x` are one condition, and it
is stated as `n = x` (all components equal), which a double evaluation decides exactly: `L` computed in doubles from
`0.3, 0.59, 0.11` can differ from an all-equal triple's components by a rounding, and a test of `n = L` would then take
the quotient of two roundings. For the same reason an evaluation in floating point forms ClipColor's offsets and
denominators from the differences `C - n`, which are exact near the ray: `L - n = Lum(C - n)`, `x - L = (x - n) - (L -
n)` and `C - L = (C - n) - (L - n)`, equal in the reals to the literal ones. `Lum(C - n)` is a sum of terms that are
not negative, so it is positive whenever the components are not all equal, while `Lum(C) - n` rounded can be 0 (or
negative) a rounding away from the ray, which takes the literal step to `0 / 0` (shape-cpu's fuzzer found it); and
the quotients `(C - L) / (L - n)`, whose real values are bounded (B9), are then quotients of accurate small numbers.
A step is taken only when its denominator, so formed, is positive, which is also how the all-equal form is decided
(every difference is 0). Off the ray the step does apply, so ClipColor is discontinuous there (out of range only):
the step takes `n` to 0 however near the triple is to grey. SetSat divides only when `Cmax > Cmin`. The modes'
discontinuities in the reals are where W3C puts them: dodge at `Cs = 1` approached from above with `Cb > 0` (out of
range), burn at `Cs = 0` approached from below with `Cb > 1` (out of range), and ClipColor's and SetSat's quotients
where components meet. They are kept, and the vectors test the exact point and each side.

**B11 Alpha.** The result's alpha is source-over's for every mode (B2), so the modes differ only in color. `PLUS`'s
clamp (N4) is not extended to them; nothing in B2 is clamped but by `sat`.

**B12 Normal.** There is no `NORMAL` value. W3C's `normal` (`B = Cs`) makes B2 `cs (1 - Ab) + cb (1 - As) + As Ab Cs =
cs + cb (1 - As)`, `SRC_OVER` exactly, so a front end lowers `normal` to `SRC_OVER`, or to no group (one spelling, one
hash). The oracle's self-test checks the identity.

**B13 Sinks.** A sink claims each mode it composites in `caps.composites` (bit `1 << op`; 28 values fit in 32 bits). One
it lacks is `REFUSED`, reason `COMPOSITE`, by the planning pass (S6, `gshscene_caps_disposition`), never drawn as
another mode; a sink claims an operator only once its compositor knows it (shape-cpu named its operators before this
enum grew, so that it never claimed a mode it would have drawn as `CLEAR`). A group blended in another space without
`BLEND_SPACES` is `APPROXIMATED` (`BLEND_SPACE`), as any group is. A writer spells the mode by its name. The test sink
records it (its group record's `composite=N`). No new reason, class or cap flag.

**B14 Hash and dump.** No spelling changes. The list's and version's `u8` composite holds 13 to 27, the dumps print the
number as before, and every format stays 1. No committed hash changes: no list before the modes could hold a value
past 12.

## Transparency groups (normative; PDF's model; color-paint story P3)

PDF's transparency model (ISO 32000-1, section 11) has two kinds of group the N-rules do not: a **non-isolated** group,
whose content composites with what was painted before the group, and a **knockout** group, each of whose elements
composites with the group's initial backdrop rather than with the elements before it; and a group may have a **soft
mask**. They are defined here in full so that a later sink composites them without a change to the waist. A sink
refuses them until it claims them (S19). In real arithmetic, as N1 to N14. `tools/composite-oracle.py` states T1 to T7 a second
time in exact rationals and checks them against itself and against ISO 32000's own straight-color formulas (written there
independently, `pdf_literal`), and `tools/gen-composite-vectors.py --groups` commits known answers for the four
combinations of isolated and knockout, in range and with blend modes, as `tests/group_vectors.h` (installed for sinks);
`tests/ref_composite.h`'s `evaluate_general` agrees with them.

**T1 The fields.** A group (`GSHSCENE_Group`, a group node) has `isolation` (`ISOLATED` 0, the default, or
`NON_ISOLATED` 1), `knockout` (0, the default, or 1) and `soft_mask` (NULL, the default, or a mask resource of the list's
store, which the list or node holds: T7, MK1) and a `soft_mask_map` (MK6). The defaults are every group that existed before the fields,
so formats stay 1: a default group's hash and dump are spelled exactly as before, and a group with a field that is not
the default sets bit 7 of its `u8` composite and writes `u8` flags (1 non-isolated, 2 knockout) and `u64` the mask's
content hash after it (MK13 adds the placement), and ` isolation=N knockout=N mask=<hash> maskmap=<hash>` in its dump line (list.h,
version.h). Equality compares them, the mask by handle. A mask's picture counts toward the picture nesting as an
instance's does (MK12); the walk of a list's expansion does not enter it, and the planning pass does (MK9).

**T2 Shape and opacity are kept separate.** Each element painted into a layer has a **shape** `f` in `[0, 1]`, how much
of the pixel it covers: a fill's geometric coverage `k` times the clips in force (N7, N9) (and a soft mask of
PDF's alpha-is-shape kind, MK7); and an **opacity source** `S`, premultiplied, whose alpha `q` is in `[0, 1]`: the paint's
alpha (N7, N10, N14, G12), a group's opacity (and an opacity soft mask, MK7). The two are multiplied only where a formula
below multiplies them (`f q`). **The waist never merges them**: no item, field, record call or sink interface folds a
shape into an opacity or the reverse, because a knockout group needs the shape alone, and a shape or opacity mask
must reach the right one.

**T3 The element step.** In a layer with value `L` and initial backdrop `L0` (T4), an element of shape `f`, operator
`op` and source composites onto its **backdrop** `Bk`, which is `L` (the layer as the elements before it left it) in a
group that is not knockout, and `L0` in a knockout group. For PDF's operators (source-over and the blend modes; W3C's
`normal` is source-over, B12), with `A = (a, Aa)` the source with both its shape and its opacity applied (`A = f S`, `Aa
= f q`):
`L' = sat((1 - f) L + (f - Aa) Bk + T)`, with `T = a` for source-over and `T = a (1 - Ab) + Aa Ab sat(B(Cb, Ca))`
(`Cb`, `Ca` un-premultiplied as B2 does) for a blend mode, and alpha `(1 - f) AL + (f - Aa) Ab + Aa`. For every other
operator, `L' = sat((1 - f) L + f op(S, Bk))` with `S` the opacity source alone. The layer's **group alpha** `Ag` (the
group's own coverage, without the initial backdrop) starts at 0 and steps alike, with 0 for its backdrop in a knockout
group: `Ag' = (1 - f) Ag + (f - Aa) Agb + Aa` for PDF's operators and `(1 - f) Ag + f alpha(op(S, (0, 0, 0, Agb)))` for
the others (an operator's alpha depends only on alphas), `Agb = Ag` (not knockout) or 0 (knockout). The **group shape**
`fg` starts at 0 and is `fg + f - fg f` after each element. This is PDF's formula multiplied out on premultiplied values:
PDF writes `Ai Ci = (1 - fs) Ai-1 Ci-1 + (fs - As) Ab Cb + As ((1 - Ab) Cs + Ab B(Cb, Cs))` and `Ai = (1 - fs) Ai-1 + (fs
- As) Ab + As`, with `(Cb, Ab)` the element's backdrop as above.

**T4 The initial backdrop.** An isolated group's layer starts at `(0, 0, 0, 0)` (N6). A non-isolated group's starts at
the backdrop it has as an element of its parent (T3: the parent's value, or the parent's initial backdrop when the parent
is knockout), converted (N3) from the parent's space into the group's. The root is the target and is neither.

**T5 The group's result.** At the pop, the group's own result takes the initial backdrop out: `G = sat(L - (1 - Ag) L0)`
on the color channels, with alpha `Ag` (for an isolated group `L0 = 0` and `G = L`). This is PDF's `C = Cn + (Cn - C0)
(A0 / Agn - A0)` on premultiplied values. `G` is converted to the parent's space (N3) and is an element of the parent: for
PDF's operators with shape `m fg` and `A = m o G` (PDF's group as an object: shape `fg`, opacity `Ag / fg`), and for every
other operator with shape `m` and `S = o G` (it acts on its whole clip region, N8, N13), where `m` is the product of the
clips in force at the push and `o` the opacity.

**T6 The N-rules are the default case.** With every group isolated and not knockout, `L0 = 0` and `Bk = L`, so T3 is N5's
`apply(L, S, f, op)` (for PDF's operators `(1 - f) L + (f - Aa) L + T = op(A, L)`, which is `apply` with `m = f` by B4);
`Ag` steps exactly as the layer's alpha does from 0, so `G = L`; and T5's element is N8's composite: for PDF's operators,
`(1 - m fg) P + (m fg - m o AG) P + T(m o G)` is `op(m o G, P)` = `apply(P, o G, m, op)` by B4, whatever `fg`; for the
others it is N8 word for word. A fill is N7. So N5 to N9 are T1 to T7 at the defaults exactly, and the generator requires
the general model to give every committed case of `composite_vectors.h` in exact rationals.

**T7 The soft mask.** The slot names a mask resource (MK1, in the section "Masks" below), a picture read as alpha or luminance through a
transfer; MK2 to MK7 define the value and its place in T3 to T5: at the group's pop it multiplies the group's opacity
source or its shape.

**S19 Sinks.** A sink claims `GSHSCENE_CAP_GROUP_NON_ISOLATED`, `_KNOCKOUT` and `_SOFT_MASK` for what it composites, and
`mask_native` for the mask features (MK9) it has; without them the planning pass refuses the group (`GROUP_ISOLATION`,
`GROUP_KNOCKOUT`, `SOFT_MASK`, `MASK_FEATURE`, in that order, after `COMPOSITE`), so it is never drawn as a default
group or a different mask. shape-cpu claims all three, with every mask feature; the test sink's configurations claim them as MK14 says.

## Masks (normative)

A mask is a resource (`mask.h`) that a group's soft-mask slot names. It turns a rendered picture into a number `v` in
`[0, 1]` at every pixel, and that number multiplies the group's opacity or its shape at the group's pop (MK7). It is
defined here in full, in real arithmetic as N1 to N14, so that every sink (a CPU reference, a GPU sink, a writer whose
format has soft masks) gives one answer and no sink decides a meaning later. `tools/composite-oracle.py` states MK2 to
MK7 a second time in exact rationals and checks them against themselves; `tools/gen-composite-vectors.py --masks`
commits known answers as `tests/mask_vectors.h` (installed for sinks, beside `group_vectors.h`) for every mode, transfer
kind, backdrop and acts-on, under all four isolated and knockout parents and under operators other than the default;
`tests/ref_composite.h` agrees with them. `sat` is N1's saturation and `clamp01(x) = min(max(x, 0), 1)`.

A mask is **raster-only**: its value is a function of the rendered mask picture at the sink's pixel grid, so a sink
with no pixels (a toolpath) refuses it, and a writer keeps it by handle for a format that has masks. The picture inside
it is ordinary content, vector until a sink renders it. A mask has no extent of its own and is not a clip (MK5, MK8).

**MK1 The resource.** Kind `GSHSCENE_RESOURCE_MASK`. `GSHSCENE_Mask` is plain data validated by
`gshscene_store_intern_mask`: `picture` (a picture resource of the same store, required, retained); `mode` (`ALPHA` 1 or
`LUMINANCE` 2; zero is `ERR_INVALID`, so a front end must say); `coefficients` (`W3C` 0, `REC709` 1, `LUM` 2, `SPACE_Y` 3:
MK3); `space` (an N1 space, the luminance space `L`; zero means `L = R`); `render_space` (an N1 space, `R`, the space the
picture is blended in; zero means the blend space of the layer the masked group composites into, `Bp`, as a group's
zero does); `backdrop` (three finite components, each of magnitude at most `2^16`, and `backdrop_space`, an N1 space,
zero meaning `L`: the opaque color the picture is composited over, MK2; zero is black); `transfer` (MK4); `acts_on`
(`OPACITY` 0 or `SHAPE` 1). **One spelling:** in `ALPHA` mode `coefficients`, `space`, `backdrop` and `backdrop_space`
are zero (`ERR_INVALID` otherwise), because alpha has no color and a field that cannot matter must not split a
handle. A space outside N1 is `ERR_UNSUPPORTED`, a component or exponent past its bound `ERR_LIMIT`, decided after every
`ERR_INVALID`, as colors are. Equal content is one handle; a hash never decides equality. The dump is a header and the
picture's hash, never its items.

**MK2 The mask's value.** Let the masked group be pushed over a layer whose blend space is `Bp`, `R` the mask's
resolved render space (`render_space`, or `Bp` if zero) and `L` its resolved luminance space (`space`, or `R` if zero).
Let `G_m(p) = (c, a)` be the premultiplied layer, in `R`, that the mask's picture leaves when it is drawn **as its own
isolated, non-knockout group** (N6 to N9, with `R` as the group's blend space) in the frame of MK6, at the point `p` of
the sink's pixel grid; `(0, 0, 0, 0)` where it drew nothing. A paint inside the picture whose color space is zero is in
the **render target's** space, as everywhere, not in `R`: it is converted into `R` like any paint painted into a group,
exactly as the paints of an ordinary transparency group are converted into the group's blend space (ISO 32000-1, Table 147,
entry CS, which is the space colors are converted into when painted into the group, and 11.3.4; a soft mask is derived from
such a group, 11.6.5.2). `R` is where the picture is blended and where `G_m` is stated, not a
retelling of what its paints mean; CSS Masking converts only at the luminance step, which is `R -> L` below. A paint that
names a space is converted from it. Then the value `v(p)` in `[0, 1]` is:
- `ALPHA`: `v = clamp01(TR(clamp01(a)))`.
- `LUMINANCE`: `(c_L, a) = convert(G_m, R -> L)` (N3 on the premultiplied value: un-premultiply, convert the straight
  color, premultiply); `B_L` the backdrop converted (N3) into `L`; `r = sat(c_L + (1 - a) B_L)` (the picture composited
  source-over onto the opaque backdrop, **in `L`**); `y = sat(k_r r_r + k_g r_g + k_b r_b)` with `k` MK3's coefficients;
  `v = clamp01(TR(clamp01(y)))`.

`TR` is MK4's. The luminance is of the **premultiplied** result over the backdrop, so "luminance times alpha" (SVG, CSS)
and "composite over the backdrop, then take the luminosity" (PDF) are one rule: with a black backdrop `r = c_L`, which is
`a` times the luminance of the straight color. The value is a function of the pixel's rendered layer, **not** the
area average of a per-subpixel mask: the transfer is applied after the pixel is rendered, as every renderer does. The
clamps are part of the definition: T2 requires shape and opacity in `[0, 1]`, and a luminance of a wide-gamut or
out-of-range color (N1 allows components to `2^16`) is not.

**MK3 The coefficient sets.** Exact rationals: `W3C` `(2125, 7154, 721) / 10000` (CSS Masking's and SVG's
`luminanceToAlpha`; the default); `REC709` `(2126, 7152, 722) / 10000`; `LUM` `(30, 59, 11) / 100` (the non-separable blend
modes' `Lum`, and the weights PDF's informative text gives `DeviceRGB`); `SPACE_Y` the Y row of the RGB-to-XYZ matrix of
N3 for the luminance space (exact in the reals, from the primaries and white). **Every set sums to exactly 1**, so a gray
`r = g = b = x` has luminance `x` (`SPACE_Y` because the white's `Y` is 1). They apply to the components of `L` **as
they are**, encoded or linear as the space is; the front end names `L`, the scene never converts for it.
`gshscene_mask_resolve` returns the set as doubles (the nearest double of each rational; `SPACE_Y` within
`GSHSCENE_RESOLVE_TOLERANCE` of the exact row) together with the resolved `R`, `L` and backdrop spaces, so every sink uses
the same numbers. Which set a format uses is the front end's choice, not the scene's; a wrong choice is silent, so a
front end states it.

**MK4 The transfer.** A transfer is one of: `IDENTITY`; `EXPONENTIAL {c0, c1, n}` (PDF function type 2):
`c0 + x^n (c1 - c0)`, `n` finite in `[0, 2^16]`, `0^0 = 1`, the power through `gmath_pow`; `TABLE {s_0 .. s_{m-1}}`
(PDF type 0 of order 1 on an equally spaced grid over `[0, 1]`, `m >= 2` finite samples): `u = x (m - 1)`,
`i = min(floor(u), m - 2)`, `t = u - i`, `s_i + t (s_{i+1} - s_i)`; `STITCHING` (PDF type 3), `k >= 1` pieces
`{lo, hi, e0, e1, leaf}` with `lo_0 = 0`, `hi_{k-1} = 1`, `hi_i = lo_{i+1}`, `lo < hi`, `e0, e1` in `[0, 1]` and `leaf` an
`IDENTITY`, `EXPONENTIAL` or `TABLE`: the piece with `lo <= x < hi` (the last also takes `x = 1`; at a boundary it is
the upper piece), `x' = e0 + (x - lo)(e1 - e0)/(hi - lo)`, the value `leaf(x')`. Nested stitchings are flattened by the
front end, exactly (composing the affine encodes), so the resource is one level and bounded. The input is clamped to
`[0, 1]` first and the output is clamped (MK2); a NaN is 0. A function a front end cannot spell (a calculator function,
a sampled function of higher order) is sampled into a `TABLE` and reported `APPROXIMATED`. Limits: at most 256 pieces
(`GSHSCENE_MASK_MAX_PIECES`) and 4096 samples in all (`GSHSCENE_MASK_MAX_SAMPLES`), past them `ERR_LIMIT` at intern.
`gshscene_mask_transfer` is the one evaluation; a GPU sink bakes a table from it or evaluates its own within its stated
tolerance.

**MK5 Outside everything the picture draws.** Where `G_m(p) = (0, 0, 0, 0)` the value is **the transfer of the backdrop's
value**, not 0: `ALPHA`: `TR(0)`; `LUMINANCE`: `clamp01(TR(clamp01(k . B_L)))`. It holds over the whole plane: the mask
has no extent of its own. A format's mask region (SVG's mask region, CSS's `mask-clip`, PDF's `/BBox`) is lowered into
the picture as a clip, which makes the value outside it the outside value (0 for a black backdrop and the identity
transfer). A mask placement (MK6) that is singular makes every item of the picture degenerate, so the value is the
outside value everywhere, with no notice (a fill with a singular map draws nothing silently too; a notice is for a paint
that needs the inverse).

**MK6 The frame.** A list's group push has no frame of its own (emission folds every group's map into the items inside
it), so the mask's placement is a field of the group. The mask picture is drawn under the chain `T I_1 ... I_k` of the
maps of the instances enclosing the group's push (the last being the target's), preceded by the group's **mask map**
`Q` (the mask's space to the space of the group's items): `soft_mask_map` in `GSHSCENE_Group`, a zero-filled map meaning
the identity; a group node's `soft_mask_map`, in the node's own space as `clip_map` is, composed by emission with the
group's accumulated map exactly as the clip's is. The mask resource stays context-free, so one mask is one handle
however many places use it (a writer emits one `SMask`; a GPU sink caches one texture). A picture's own items keep their
own maps. Its `FOREGROUND` and `PALETTE` paints resolve against the list that draws, as an instance's picture's do (N10,
N14); a front end that wants the mask's own color bakes it. The mask never sees the clips in force around the group (N9:
those multiply once, at the pop) nor the group's content.

**MK7 At the group's pop (completes T3 to T5).** With `v(p)` from MK2, T5's element changes by one substitution:
- `OPACITY` (the default; SVG, CSS, PDF without alpha-is-shape): **`o` becomes `o v(p)`**, for PDF's operators (shape
  `m fg`, `A = m o v G`) and for every other operator (shape `m`, `S = o v G`).
- `SHAPE` (PDF with alpha-is-shape): **`m` becomes `m v(p)`**, for PDF's operators (shape `m v fg`, `A = m v o G`) and
  for every other operator (shape `m v`, `S = o G`).

The clip product `m`, `v` and `o` are multiplied with no clamp or rounding between them, so the order "clip, mask,
opacity, then blend and composite" (CSS Compositing's and PDF's) is a product followed by T5's composite. Nothing merges
shape and opacity (T2): the two cases differ only in which of T3's inputs gets `v`. **When they differ:** a *bounded*
operator that is affine in the source (source-over, the blend modes and every Porter-Duff operator that is zero where
the source is zero) gives the same answer whether the whole operator is weighted by the shape or the source is scaled by
the opacity; the two differ **only when the parent layer is a knockout group** (T3: the backdrop `Bk` is not the layer
`L`). **`PLUS` is affine in the source only below its clamp.** With `S = o G` the source before `v` and `Bk` the backdrop,
the shape gives `(1 - v) Bk + v min(1, S + Bk)` and the opacity `min(1, v S + Bk)` in each premultiplied component. They
are equal wherever no component has `S + Bk > 1` (and for `v` of 0 or 1, or a component of `Bk` that is 1), and they
differ under **every** parent wherever the clamp binds in a component with `0 < v < 1` and that component of `Bk` below 1:
the shape gives `Bk + v (1 - Bk)` and the opacity `min(1, Bk + v S)`, which is larger. An
*unbounded* operator (`DEST_IN`, `SRC`, `SRC_IN`, `SRC_OUT`, `CLEAR`: those that change the backdrop where the source is
zero) takes the shape as a weight on the whole operator, `(1 - f) L + f op(S, Bk)`, and the two **differ under every
parent**. The vectors cover the unbounded operators and the bounded ones below their clamp; the clamped side of `PLUS` is
held by each sink's own tests. A masked group may be non-isolated or knockout (T4, T5 compute `G` first; the mask
then acts on `G`). A mask on one fill is a group of one. The group's `opacity`, `composite` and `blend_space` keep their
meanings.

**MK8 A clip is not a mask.** A clip is a geometric region with exact-area coverage that multiplies what it clips (N9); a
mask is a per-pixel value of a rendered picture. Neither is lowered as the other. In particular **a union clip is never
lowered as an alpha mask**: a mask leaves a seam along an edge two clip shapes share, because two pixels each half
covered compose to three quarters, not to one. The conformance suite holds the case (two abutting shapes at half
coverage in the shared pixel: the mask gives 3/4 where an exact union gives 1).

**MK9 Planning and the report.** The planning pass (S-rules below) **enters a mask's picture**: it plans every item of the
picture as it plans an instance's, with the chain of maps `T I_1 ... I_k Q` for the dispositions that need it (gradient
and stroke notices, map predicates), and reports with the chain `[... , i, j ...]` where `i` indexes the group push
whose mask it is and `j` the item inside the picture; entries sort as chains do, so a mask's entries come before the
group's content's. The expansion count, the progress units and the cancel bound are unchanged: a mask's items are work
inside the group's pop. The group's own refusals, in order: `COMPOSITE`, `GROUP_ISOLATION`, `GROUP_KNOCKOUT`, `SOFT_MASK`
(no `GSHSCENE_CAP_GROUP_SOFT_MASK`), then **`MASK_FEATURE`**: the sink's `mask_native` caps field is a set of
`GSHSCENE_MASK_NATIVE_*` bits (`ALPHA`, `LUMINANCE`, `BACKDROP` (a nonzero backdrop), `TRANSFER_EXPONENTIAL`,
`TRANSFER_TABLE`, `TRANSFER_STITCHING`, `COEFF_W3C`, `COEFF_REC709`, `COEFF_LUM`, `COEFF_SPACE_Y`, `SPACES` (`L`, `R` or
the backdrop's space other than the enclosing one), `ACTS_ON_SHAPE`); `gshscene_mask_required` is the set a mask
needs; one missing is `REFUSED` `MASK_FEATURE`, `second` naming the missing bits, found by the plan so a strict render
leaves the target untouched. A mask is never drawn as another mode.

**MK10 What a front end owes.** Each front end owns its lowering; the waist asks for these. PDF applies a soft mask **to
each object painted while it is in the graphics state**, so a PDF front end wraps each such object in a group of one with
the mask (a mask on a group of several objects is a different picture: the objects would composite before masking). PDF's
mask frame is the CTM at the `gs` operator (the soft-mask group's `Matrix` composed with it, as `Q`). Alpha-is-shape
also reinterprets the constant alpha as shape, which the scene spells as a group's opacity; the front end lowers a
constant alpha under it as a constant shape-acting mask: an `ALPHA` mask over an empty picture with an `EXPONENTIAL`
transfer `{c0 = c1 = ca}`, whose outside value (MK5) is the constant everywhere. An image's `/SMask` of other dimensions
than the image is a group holding the image fill, masked by a `LUMINANCE` mask (`LUM` for `DeviceGray`) whose picture is
the gray image's fill. SVG: a `<mask>` is a mask whose picture holds its children with the region as a clip; `maskUnits`
and `maskContentUnits` become maps; a `mask` on a child inside the mask is a mask of a mask. CSS: each layer's
`mask-mode` selects `ALPHA` or `LUMINANCE`, a luminance layer inside a multi-layer stack is converted to alpha first (a
group holding an opaque fill, masked by that layer's luminance mask), and layers combine with N4's operators in an alpha
mask (`add` source-over, `subtract` source-out, `intersect` source-in, `exclude` xor; the bottom layer first);
`mask-clip`, `mask-origin`, `mask-size`, `mask-position` and `mask-repeat` are clips, maps and image-paint extends.
Canvas 2D has no mask (`destination-in` is a composite, already expressible). PDF's image `/Matte` and `/SMaskInData`
have no counterpart: a front end un-preblends or reports `APPROXIMATED`.

**MK11 Bounds and damage.** A masked group's bounds and damage are **its content's**; the mask never enlarges them (a
nonzero outside value only means the mask does not shrink them) and is not used to shrink them either. A change of the
group's mask (a different handle) or of its placement **damages the group's content bounds in both versions** (and the
whole target if the group's operator is unbounded, N13). Pictures are immutable, so a mask's picture cannot change
under a handle.

**MK12 Limits.** A mask's picture counts toward the picture nesting exactly as an instance's does: a group naming a mask
whose picture holds a group naming a mask is one more level. The group push itself is not refused; the limit
(`max_picture_depth`) fires where a picture holding the masked group is interned (`ERR_LIMIT` from
`gshscene_store_intern_picture`) and where a version is published, which is where an instance's does. Also: MK4's pieces
and samples, MK1's component and exponent bounds. Each is asserted at its bound and one past it.

**MK13 Hash, dump, equality, the node.** A group with a field that is not the default sets bit 7 of the composite byte and
writes `u8` flags and the `u64` content hash of the mask (0 for none) as T1 spells it; **after** the mask hash, when the
mask is not 0, it writes the `u64` hash of `Q` (the identity's, if zero-filled). The dump line adds `mask=<hash>
maskmap=<hash>`. Equality compares the mask by handle and `Q` bit for bit; `Q` without a mask is `ERR_INVALID`, and a
group with no mask reads back zero-filled. A group node has `soft_mask_map` (the identity from `gshscene_node_init`); a node with
a mask map and no mask is `ERR_INVALID`; `edit` sets, diffs and damages it (MK11). The mask's content hash is over the
kind, the picture's hash, `mode`, `coefficients`, both spaces, the backdrop's bits and space, `acts_on` and the canonical
transfer (mask.h spells it). Every format stays 1, and a group with no mask hashes and dumps as before.

**MK14 Sinks and the test sink.** A sink claims `GSHSCENE_CAP_GROUP_SOFT_MASK` and `mask_native` for what it composites.
The test sink's writer-like configuration records a mask **once per handle**, in a record holding the hash, mode,
coefficients, spaces, backdrop, acts-on, transfer and the picture's hash (never its items), and the group's record
names it, as a writer emits an `SMask` once; its raster-like configuration claims the flag with every feature; its
toolpath-like one claims neither, so a mask is refused `SOFT_MASK`. `tests/sink_conformance.h` runs the cases for these
against every sink.

## Filters (normative; FL1 to FL25)

A **filter** processes a group's result at its pop: a region and a directed acyclic graph of primitives (Filter Effects Module Level 1: offset,
flood, merge, blend, composite, color matrix, component transfer, Gaussian blur, drop shadow, morphology, convolve matrix, tile, image,
displacement map, turbulence, diffuse and specular lighting). SVG's `filter`, CSS's `filter` and `backdrop-filter`, `box-shadow` and
`text-shadow` are all lowered onto it by a front end. This section is the contract between the waist and a sink; `filter.h` is the resource.

**D-FL1 The resource and the slot.** A filter is a resource (kind 16) interned by content, and a group names it in its `filter` slot, as it
names a soft mask. The retained scene's group node carries the slot, emission passes it to the list's group push, and a copy into another
store copies it (and the images its `IMAGE` primitives name). A filtered group is isolated and not knockout (FL9: the standard defines neither
together), `ERR_INVALID` otherwise; a filter of another store, or a resource of another kind, is `ERR_INVALID`. A group without a filter is
hashed and dumped exactly as before: a group with one sets the high bit of its composite byte and bit 2 of its flags byte, and writes the
filter's content hash after the mask's and its placement, `u64`; the dump line gains ` filter=<hash>`.

**D-FL2 User space.** Every length of the resource (region, subregions, deviations, offsets, radii, light positions) is in the space of the
group's items; a front end resolves `objectBoundingBox` units into it before it interns the filter. No map is carried: the group's composed
map (the enclosing instances' maps, then the target's) is the filter's map to the device.

**D-FL3 Region.** `EXPLICIT` (four finite numbers, `width, height >= 0`; a zero side is an empty region and the group draws nothing) or
`AUTO`, which is what CSS filter functions mean: the sink derives the region from the group's content and each primitive's reach (FL5).

**D-FL4 The graph.** Primitives are in one array. Primitive `i` takes inputs `PREVIOUS` (the default: primitive `i - 1`, or the source graphic for
the first), `SOURCE_GRAPHIC`, `SOURCE_ALPHA` or `RESULT(j)` for `j < i`, so the graph is acyclic by construction and the last primitive is the
result. `BackgroundImage`, `BackgroundAlpha`, `FillPaint` and `StrokePaint` are not inputs (Filter Effects 1 removed them): a front end lowers
each to an empty `FLOOD`, transparent black.

**D-FL6 Arithmetic and color.** A primitive is defined in real arithmetic on premultiplied RGBA of the layer, rounded to `double`, as every
layer of a sink is (S11); the browsers' 8-bit intermediates are not the definition. A primitive works in its own color space
(`color-interpolation-filters`, `linearRGB` by default, `sRGB`), its inputs converted by N3 and its result converted back at the end.

**D-FL8 Resolution.** The filter works on the **device grid**: a user length `l` along an axis becomes `l s` pixels, `s` the column norm of the
composed map's linear part, for a map that is axis aligned (a scale, a mirror, a turn by a multiple of 90 degrees, composed). A map with
another rotation or a shear needs the sink's `CANONICAL_SPACE` feature: the group is drawn in the space with the rotation taken out, filtered
there, and drawn back through the rotation with bilinear sampling. shape-cpu makes the canonical layer by resampling the group's device layer (bilinear at the pixel centers, about the region's center) and resamples the result back, so the filter's axes follow the element's, and claims `CANONICAL_SPACE`. `gshscene_filter_axis_aligned` is the test the planning pass uses.
**The region and the subregions are cut on the pixel grid.** A region or a subregion whose device rectangle has a fractional edge is taken outward to whole pixels (floor of the near edges, ceiling of the far ones), and a pixel is inside or outside it, not weighed by the area the rectangle covers. Chromium, Firefox and resvg draw a flood in a fractional region so (a rect at 20.3 floods from pixel 20, and one ending at 70.6 floods through pixel 70); the weighed edge this design had before was the sink's own choice, and no engine shares it.

**The source outside the target.** A sink draws a group into the target's extent, so a filter's source outside it is not there for the filter: an offset, a tile,
a blur or a light that would bring it in finds transparent black (the browsers and the references draw the filter over its whole region). `gshscene_filter_reach` gives
the device rectangle that a closed list's filters read, through the instances' maps and the target's: the region of a filter with an `EXPLICIT` one, and of a filter
with none (`REGION_AUTO`, as CSS filter functions are) what its primitives bring into the extent the caller asks for, group in group; a caller that wants the whole of a
filter draws over the extent joined with it (a raster of that size, the target map moved by its origin) and keeps the part it asked for. A front end's examples and
its conformance runner do so, the extent a side's size at most beyond the target.

**D-FL9 Blur.** Standard deviation `s` per axis. For `s >= 2` three box blurs of width `d = floor(s 3 sqrt(2 pi) / 4 + 1/2)` (odd `d` centered;
even `d` as two boxes of width `d` offset by half a pixel and one of width `d + 1` centered); for `s < 2` a truncated Gaussian of radius
`ceil(3 s)` with weights `exp(-x^2 / (2 s^2))` normalized to sum 1. `s = 0` on one axis blurs the other only. The edge is transparent black
(`NONE`); `DUPLICATE` and `WRAP` are the feature `EDGE_DUPLICATE_WRAP`.
The `mirror` mode reflects at the edge with the edge pixel repeated, and its edge is the box of the input's subregion intersected with the primitive's own subregion: a backdrop blur takes its element's border box as the primitive's subregion (Filter Effects 2, "Filtering and Clipping"). A sink claims it as `EDGE_MIRROR`.

**D-FL10 Limits** are asserted by their bound and are `ERR_LIMIT` after every `ERR_INVALID`: 256 primitives, 1024 convolution kernel entries,
4096 table, matrix and kernel values over the filter, 256 merge inputs, 16 octaves, magnitudes to 65536.

**D-FL11 Capabilities and refusals.** `GSHSCENE_CAP_GROUP_FILTER` (bit 23) is the flag; `filter_native` in the caps names what the sink draws: bit
`kind` for each primitive (1 to 17), `REGION_AUTO`, `CANONICAL_SPACE`, `EDGE_DUPLICATE_WRAP`, `BACKDROP`. The planning pass refuses a filtered group, after the
soft mask's refusals, with `FILTER` (46) when the flag is missing, `FILTER_PRIMITIVE` (47, the missing bits in `second`) when a primitive or a
feature is, and `FILTER_MAP` (48) when the group's composed map is not axis aligned and `CANONICAL_SPACE` is missing. A refused group's block is
skipped (S24) and is never drawn as an unfiltered group. The test sink claims all of it and records the group's filter by handle.

**D-FL12 Hash and dump.** The content is one canonical byte string (`filter.h`, "Hash, dump") of the fields each kind uses, `-0` spelled `+0`; the hash is FNV-1a
over `u32` 1, `u32` 16, `u64` its length and its bytes, and equality compares the strings and an image's handle. A test restates the hash from
the text of the header.

**What each primitive computes** (FL10 to FL19, with the standard's definitions): `OFFSET` shifts by the deviation in device pixels, a fraction of a pixel by the linear weights of the two
pixels it falls between (Chromium, Firefox and the references draw a fractional offset so; a whole one copies); `FLOOD` is the premultiplied color times its opacity over the subregion; `MERGE` is source-over in order; `BLEND` and
`COMPOSITE` use the group blend functions and Porter-Duff operators of the waist, and `ARITHMETIC` is `k1 i1 i2 + k2 i1 + k3 i2 + k4` on
premultiplied components clamped to `[0, 1]`, the color clamped to alpha; `COLOR_MATRIX` and `COMPONENT_TRANSFER` act on un-premultiplied color
and clamp; `DROP_SHADOW` is the offset blur of the alpha, colored, under the source; `TURBULENCE` is the standard's reference implementation at the pixel center mapped back, in the group's space: its frequency is per unit of that space and
its lattice is anchored at the point `dx, dy` (where the user space's origin lies in it), so a document scaled by a viewBox draws the noise it would at its own size; `DIFFUSE_LIGHTING` and `SPECULAR_LIGHTING` are the standard's Sobel normals and light vectors. A primitive's
result is clipped to its subregion (default: the union of its inputs' subregions, else the filter region; a given `x` or `y` moves that default without resizing it, and a given `width` or `height` sets its size). A filter's result is clipped to its region
and composited as the group's result: the opacity, the soft mask and the clips apply to the filtered result, through the group's composite (FL20).
A filtered group is picked by its content, never by its filtered result (FL24).

**FL25 A filter's picture and its slots.** An `IMAGE` primitive draws either an image (a raster resource, placed and filtered as an image paint is) or
a **slot** of the filter's picture: `use_picture` is 1 and `slot` indexes an item of `GSHSCENE_Filter.picture`, a picture resource of the same store
whose items are all instances (Filter Effects 1, `feImage` of an element: the element is drawn as a `use` of it would be). The instance's map places
the element (the front end folds the subregion's `x`, `y` and the element's transform into it); the primitive's `placement` and `rendering` stay zero
and an image is not named. The picture is present exactly when a primitive draws a slot, and a slot past the picture, an item that is not an instance,
a picture of another store or of another kind is `ERR_INVALID`. The picture is part of the filter's content: its hash is appended to the canonical
string only when there is one (so no earlier filter's hash moves), the slot is written in the primitive's image group with the hash `0` and the
rendering `0xFFFFFFFF` (no image has either), and equality compares the picture's handle. A sink that draws slots claims
`GSHSCENE_FILTER_NATIVE_PICTURE`; `gshscene_filter_required` asks for it. A filter's picture counts exactly as a mask's does (MK12): it is the picture
the group's push names (`gshscene_group_picture`), it counts toward the list's picture depth, the scene's validation, the pattern scan for
foreground and palette reads, and the planning pass enters it after the push (chain `[... , i, j]`, the group's level placed by the identity, so the
instances' own maps are the whole placement). A group has at most one such picture: a soft mask and a filter with a picture on one group is
`ERR_INVALID`, and a front end nests two groups (the mask on the outer one) instead.

**D-FL13 The backdrop slot (`backdrop-filter`, FL22).** A group's `filter_mode` (`GSHSCENE_Filter_Mode`, `list.h`) is `OWN` (0, the default: the filter
takes the group's own result) or `BACKDROP` (1: it takes the **backdrop under the group**). A nonzero mode needs a filter and the same group the filter
needs (isolated, not knockout), `ERR_INVALID` otherwise, and a value past `COUNT` is `ERR_INVALID`. The retained scene's group node carries the field
(`GSHSCENE_Node.filter_mode`), emission passes it to the list's group push, and a copy keeps it. A group in the default mode is hashed and dumped as
before; a `BACKDROP` group sets bit 3 (`8`) of its flags byte and its dump line gains ` fmode=1` after ` filter=<hash>`. A sink claims it with
`GSHSCENE_FILTER_NATIVE_BACKDROP` (bit 27 of `filter_native`), which the planning pass adds to what a backdrop group needs (`gshscene_filter_required`
reads the resource, not the group): a sink without `CAP_GROUP_FILTER` refuses the group `FILTER`, one with it and without the bit `FILTER_PRIMITIVE` with
the bit in `second`; a backdrop group is never drawn as a group that filters its own content.

**D-FL14 What a backdrop group does.** At its push the sink takes the layer of the enclosing context as it stands, over the whole render region (the
nearest isolated group's layer, or for the root the target's own pixels under the list's earlier items: Filter Effects 2's backdrop root), weighs it
by the coverage of the clips in force, runs the filter over that image in the enclosing layer's color space with the group's composed map, and replaces the
layer by `P' = (1 - w) P + w F`, `P` the layer's pixel, `F` the filter's result and `w` the clips' coverage times the group's opacity times its soft mask's
value (FL20: the result is what clip, mask and opacity act on). The group's own content is then drawn and popped as any group's, unfiltered, over the
replaced backdrop, with its own blend space and composite. The replacement is not a source-over of `F` (a translucent `F` over `P` would count the
backdrop twice).

**D-FL15 Where a backdrop group is refused.** Under a non-isolated or knockout parent, or one with a knockout ancestor, the enclosing layer carries the parent's
own backdrop and group channels beside its pixels, and replacing a pixel would leave them describing another image: the sink refuses the group
`FILTER_BACKDROP` (49) at the render, where the enclosing group is known (the planning pass cannot see the enclosing group of an instance's picture); its block
is skipped. A sink that cannot say what the backdrop is inside a pattern's tile refuses the use painted with the pattern. `vector` has no CSS box model and
does not lower `backdrop-filter`.

`REGION` (50) is the other reason only a sink can find: a writer whose format cannot state the region a fill or stroke covers refuses the item at the render, from its geometry, and skips it; the planning pass cannot see it, `APPROXIMATED` is never used for it, and under strict it stops the render at the item as any refusal while drawing does. The DXF writer is the first user (its HATCH is a set of closed, simple, separate loops filled by odd parity).

## Gradients (normative; color-paint story P1)

In real arithmetic, as N1 to N14. Each rule is in `paint.h` too; tests, plants, the oracle and the vectors cite them.
`tools/gradient-oracle.py` states them a second time, sharing no code with the library: exact rationals for linear,
exact arithmetic in Q(sqrt D) for radial (every comparison decided by signs), and a 110-digit `decimal` angle for sweep
with a stated bound (1e-60 on `t` for `|a1 - a0| >= 1e-6` turn); `tools/gen-gradient-vectors.py` commits its answers
as `tests/gradient_vectors.h` (installed for sink libraries), rejecting a sample point within 1e-30 of a
discontinuity, and `tests/ref_composite.h`'s evaluator agrees with them, bit for bit where the case is exact and within
1e-12 otherwise.

**G1 The resource.** `{kind, geometry, map, stops, extend, space, premultiplied}`: `kind` linear, radial or sweep; `map`
a valid 2D map from gradient space to the local space of the item that paints with it (before the item's map; a valid 3D map is
`ERR_UNSUPPORTED`, as a 3D map is everywhere at the waist, decided after every validity check and before the bounds, and a map
that is not valid is `ERR_INVALID`; an image paint's map is held to the same);
`space` an N1 space, the interpolation space (zero: the target's); `premultiplied` 0 or 1. Every double is finite.
Equal content is one handle; a hash never decides equality.

**G2 The color line.** `n` stops, `0 <= n <=` G14's bound, each an offset (any finite double) and a stop
color, sorted stably by offset when interned; hash, dump and equality see the sorted line. `o_first`, `o_last` and
`P = o_last - o_first` are of the sorted line.

**G3 Stop colors.** A stop color is a solid, foreground or palette paint by N7, N10 and N14's rules. Nothing is
converted at intern. At draw time every stop is resolved (a foreground or palette stop against the drawing list's
foreground and palette) and converted by N2/N3 into the interpolation space (`space`, or the target's resolved space
when zero; a stop's zero space is the target's too) by `gshscene_gradient_resolve`, which every sink calls once per
gradient per render; each component is within `GSHSCENE_RESOLVE_TOLERANCE * max(1, |c|)` (1e-13) of N3's exact value,
measured against the oracle (the worst measured is about 4.5e-15). A stop already in the interpolation space is copied
exactly. The conversion saturates as N3 says (N1), so a stop at the bound converted into a space whose transfer
raises it is `2^64` exactly. A missing palette entry refuses the fill (`PALETTE_ENTRY`). A solid stop in the target's
space is allowed only in a gradient whose space is zero.

**G4 The color function.** A stop `(r, g, b, a)`'s interpolant is `(a r, a g, a b, a)` (flag 1) or `(r, g, b, a)`
(flag 0). With no stops `C` is transparent black; with one, that stop's interpolant everywhere. Otherwise, among stops
of one offset the first is used below it and the last at and above it, and between adjacent distinct offsets `C` is the
linear interpolation of the interpolants; `C(o_last)` is the last stop's. The straight color is `C` (flag 0) or `C`
un-premultiplied (flag 1; alpha 0 gives `(0, 0, 0, 0)`), saturated as every un-premultiply is (N1). In real arithmetic
it is a weighted mean of bounded stop colors and never reaches `2^64`; a double evaluation can (an alpha a few
subnormal steps wide rounds by a large part of itself), and the saturation is what keeps it to the definition.

**G5 Extend.** Outside `[o_first, o_last]` with two or more stops: `PAD` takes the first stop below and the last
above; with `P > 0`, `REPEAT` takes `C(o_first + ((t - o_first) mod P))` and `REFLECT` `C(o_first + P - |((t -
o_first) mod 2P) - P|)`; with `P = 0`, `PAD` is G4's step and `REPEAT` and `REFLECT` draw nothing.

**G6 Where a point gets its color (AD-24).** For a fill whose chain is the target map `T`, the instance maps, the item
map `M` and the gradient map `G`, target point `q` takes the gradient-space value at `p = (T I ... M G)^-1 (q)`. A sink
samples where its own coverage definition says.

**G7 Linear.** `p0`, `p1` and an isoline direction `d` (zero: perpendicular to `p1 - p0`). With `n_d = (-d_y, d_x)`,
or `p1 - p0` when `d` is zero, `t = ((p - p0) . n_d) / ((p1 - p0) . n_d)`; an exactly zero denominator is degenerate.
COLRv1's three points lower to `d = p2 - p0` exactly, and Canvas's and SVG's two points to `d = 0`.

**G8 Radial: the two-circle cone.** With `c(w) = c0 + w (c1 - c0)` and `r(w) = r0 + w (r1 - r0)`, the value at `p` is
the color at the largest `w` with `r(w) > 0` and `|p - c(w)| = r(w)`; with none, `p` gets nothing. Negative radii are
COLRv1's and are read through `r(w) > 0`. Equal circles are degenerate. Canvas's and COLRv1's cones are this one; SVG
2 adopted it, and SVG 1.1's focal clamping is `vector`'s lowering.

**G9 Sweep (AD-6).** `theta(p)`, the angle of `p - c` in `[0, one turn)` from `+x` toward `+y` (0 at `p = c`), in the
source's unit; `t = (theta - a0) / (a1 - a0)`. With `a0 = a1`, `REPEAT` and `REFLECT` draw nothing and `PAD` is the
first stop below `a0` and the last at and above it.

**G10 Degenerate.** Never refused at record. G7's zero denominator, G8's equal circles and G9's `a0 = a1` under repeat or
reflect draw nothing whatever the stops; G5's `P = 0` with two or more stops under repeat or reflect draws nothing.

**G11 Not invertible (AD-24's open question, Corey's D7).** A gradient fill's chain is not invertible exactly when some
map of it (`T`, each instance map, `M`, `G`) has a 2x2 linear part whose determinant is exactly zero, by
`shape-geometry`'s exact orientation of that map's own doubles; no composition is formed, so a determinant too small for
a double is still nonzero. The fill draws nothing. (A retained scene's group maps are composed into the item maps of
the list it emits, and the list's chain is what G11 reads.)

**G12 The fill.** N7 with the straight color at `t` in the interpolation space, its alpha multiplied by the paint's
`rgba[3]`, converted to the layer's blend space and premultiplied; where G8, G10 or G11 says nothing, the source is
`(0, 0, 0, 0)`. A picture's foreground and palette stops resolve against the list that draws it.

**G13 Sinks.** By handle (`gshscene_resource_gradient`, `gshscene_gradient_resolve`); the scene bakes no ramp. The caps'
`gradient_kinds` name the kinds a sink draws; another kind is refused (`GRADIENT`) by the planning pass, so a sink
without gradients never draws one wrong. `gradient_extends` names the modes of the ends a sink draws (bit
`1 << mode`), and `GSHSCENE_GRADIENT_EXTENDS_DIFFERENT` says the two ends may differ; a gradient needing a bit that is
absent is refused (`GRADIENT_EXTEND`, the missing bits in `second`), so a writer with one spread method, or with no way
to leave an end unpainted, never draws one wrong. Without `GRADIENT_SPACES` a stated space other than the target's is
approximated (`INTERPOLATION_SPACE`). The planning pass reports G11, then G10, as one `NOTICE` per fill
(`MAP_NOT_INVERTIBLE`, `GRADIENT_DEGENERATE`) by the one predicate `gshscene_paint_notice`, which a sink also skips
by; a notice never fails a render. N13 extends to gradients: a changed foreground damages the shapes whose gradient has
a foreground stop, and a changed palette those with a palette stop.

**G14 Limits (color-paint story P2, Corey 2026-10-21).** Every double of the geometry of the gradient's kind, every
entry of its map (the 2x2 linear part and the translation) and every offset is zero or of magnitude in `[2^-64, 2^64]`
(`GSHSCENE_GRADIENT_VALUE_MIN`, `_MAX`), and there are at most `min(max_resource_elements, 65535)` stops
(`GSHSCENE_GRADIENT_STOPS_MAX`, COLRv1's `uint16` count). Past either, intern is `ERR_LIMIT`; a non-finite value or
another invalid field is `ERR_INVALID`, decided first. The bounds are derived from G4 to G9 so that a double evaluation
stays finite over the **sampling domain**, gradient-space points with both coordinates in `[-2^128, 2^128]`
(`GSHSCENE_GRADIENT_DOMAIN`):

| Quantity | Bound |
| --- | --- |
| an allowed value | a multiple of `2^-116`; a nonzero difference of two in `[2^-116, 2^65]` |
| G7's denominator `(p1 - p0) . n_d` | at most `2^131`; nonzero, at least `2^-232` (a sum of products of multiples of `2^-116`) |
| G7's numerator `(p - p0) . n_d` | at most `2^195`, so `|t| <= 2^427` |
| G8's `a = |c1 - c0|^2 - (r1 - r0)^2` | at most `2^132`; nonzero, at least `2^-232` |
| G8's `b = (p - c0) . (c1 - c0) + r0 (r1 - r0)`, `c = |p - c0|^2 - r0^2` | at most `2^196` and `2^260` |
| G8's `b^2 - a c` and, with `a != 0`, the roots `(b +- sqrt(b^2 - a c)) / a` | at most `2^393` and `2^430` |
| G9's `t = (theta - a0) / (a1 - a0)` | at most `2^181` |
| G5's `t - o_first`, `P`, `2P`, `(t - o_first) / P` | at most `2^431`, `2^66`, `2^66` (nonzero `P` at least `2^-116`), `2^547` |
| G4's fraction `(t - o_i) / (o_j - o_i)` | in `[0, 1]` |

With `a = 0`, G8's one root `w = c / 2b` grows without bound only as `b` goes to zero, at the edge of the cone, where a
sink states what it does. A sink evaluates inside the domain, or refuses the fill as its own limit (S6). A solid stop's
color is bounded by N1 (`2^16`) and refused with these, `ERR_LIMIT` after every validity check; its conversion is
saturated (G3).

**Recording without floats.** `gshscene_store_intern_gradient_fixed` (fixed.h) takes COLRv1's numbers for a run from a
font: integer geometry over `2^bits` (linear's rotation point becomes `d = p2 - p0`, a sweep's half turns become `v *
180 / 2^bits` degrees, each exact in a double), palette and foreground stops, and a design map of ops; the gradient map
is `design_to_model(size / upem, g) . T` about the run's first glyph `g`, where a design point lands where the glyph's
outline puts it. `gshscene_list_fill_gradient_fixed` fills a run with a gradient and a fixed alpha.

## Meshes (normative; ME1 to ME7)

The rules are in `mesh.h`. A mesh paint is what PDF's shading types 4 to 7 are (ISO 32000-1 8.7.4.5.5 to 8.7.4.5.8),
and what a triangle mesh or a mesh of Coons patches is anywhere else. Decisions behind the rules:

- **The elements are whole.** Edge flags, the lattice of type 5 and every bit depth are the front end's; a shared side
  is shared by equal numbers. A writer can emit any mesh as free triangles or unflagged patches.
- **The color is a paint, not a composite.** One point takes one element's color: the latest one, and in a folded
  patch the largest `v`, then the largest `u` (8.7.4.5.7). The paint's result is then composited once, so a
  translucent mesh does not show its own overlaps.
- **The function stays a color line.** With PDF's `Function` entry the corners carry `t`, `t` is interpolated, and the
  color is the line's: the order the standard requires. The front end samples the function into stops.
- **Colors are interpolated in the mesh's space.** A CMYK, Lab or other source space the waist does not carry is
  converted by the front end at the corners, which is approximate and its report's to say.
- **Flattening is the library's, so that every sink leaves no seam.** `gshscene_mesh_tessellate` flattens a side from
  that side's four points alone, by halving, which gives the same bits from either end. A vertex of a patch's grid on
  a side takes the nearest point of that side's flattening, so the triangles' outline is the sides' chords whatever
  the grid inside, and they cover all of it. A patch needs at most `2^8` cells a side at the tolerance asked, or it is
  refused. A sink tests pixel centers with an exact orientation, boundary included, and paints the triangles in order.
  A fold finer than a grid cell is resolved only to the cell's order.
- **The mesh's outline is not antialiased**, as the unpainted part of a gradient is not.

**SVG mesh gradients** (the drafts' `meshgradient`, not part of SVG 2 as published) use the same structure for
`type="bilinear"`: Coons patches (a straight side is a cubic with its points at thirds), a color with opacity at each
corner, later patches over earlier. `type="bicubic"` smooths the color across patches, which corner colors with
bilinear weights cannot state. **It is not built**: it would need color derivatives at the corners beside the colors,
or a front end that subdivides each patch into bilinear ones.

## The retained scene

The retained scene is a builder above the waist (AD-1, AD-9): it emits lists over interned resources and
nothing below it knows it exists. Five pieces, one header each: `version.h`, `edit.h`, `scene.h`, `diff.h`
and, for the numbers, `core.h`.

**A version** is immutable, reference counted and shareable. It is a sorted array of node pointers, so
nodes are shared between versions by reference count and the index is the version's own. A node is a
group (children in draw order, a map, an opacity, a blend space, a composite operator, an ordering context, a
layer and a depth, an optional clip), a shape (a path or glyph run under a map, a rule, a paint, a layer and a
depth), a stroke (a centerline under a map with a stroke style, a paint, a layer and a depth; SK13) or an instance
(another node of the version, drawn again).
Any node may be hidden, which is how a definition is written: drawn only through an instance. The hash of
a version is over the foreground and the nodes in ID order and nothing else, so it does not depend on the version's number,
the allocator, a handle or the history that made it; `version.h` states the spelling and
`tools/gen-scene-vectors.py` states it again.

**An edit** is what a front-end or a driver is given. It is a working view over a base version: a node it
changes is first copied into the edit and then changed, so the base is never touched, and a call that
fails changes nothing and consumes no ID. A key (a domain and a value) is bound to a node, and an upsert by
key finds the node a front-end's earlier lowering made, so IDs survive re-lowering and an identical
re-lowering touches nothing and publishes nothing. **An edit cannot publish**: publishing takes the
application's scene, which no function returns from an edit or a version; `make check-publish-types`
compiles probes that must and must not compile, and a self-test that collapses the types.

**An import** (`gshscene_edit_import`, IM1 to IM6) is how content moves between scenes, since an ID belongs to the scene that
issued it and means nothing in another. It copies a subtree of any version, of this scene or another, into the edit under a group,
as new nodes with new IDs from the counter in draw order, so that the same import into the same state gives the same IDs. It does
not carry keys (a key is its front-end's data). The resources a node names are copied into the edit's store by
`gshscene_store_copy_resource` (a resource already of that store is its own copy, so two scenes over one store share them), and an
instance is pointed at the copy of its target when the subtree holds the target and refused when it does not. It is atomic except
for the IDs it spent: a failure removes what was copied, and the counter is not wound back, because another edit may have drawn
from it since (a gap in the numbering, never a reused ID).

**A copy of a resource** (`gshscene_store_copy_resource`, CP1 to CP5) reads a resource of any kind back through its accessor and
interns it in another store, first copying what it names: a glyph run's outlines and face, a picture's items (re-recorded in
the order the list was closed in, and closed again, so the resources of every fill, stroke, clip, group's soft mask, instance and paint
are copied), a mask's picture, a pattern's tile, an image paint's image, a hatch's stroke style and a clip union's members. What shows it
whole is the content hash, which covers every field of every kind and names a resource by content: the copy of each kind, and of a
picture holding every kind of item over every other kind of resource, has the original's hash and dump (the tests check both, and
that the copy outlives the store it came from). A bound face keeps its provider and context, shared with the original, which the
caller keeps alive; the destination's limits apply and a picture's list is recorded with the default list limits.

**The scene** owns the ID counter (which is why IDs reproduce), the current version and the store. A
publish runs under its lock: it takes what each edit really changed (entries equal to the base's are
dropped), checks that the touched sets of sibling edits are disjoint and that what other publishes changed
since the edits' base does not overlap them, applies them to the current version, and validates the whole
result before anything changes: every instance's target exists, nothing is a cycle, and every structural
limit holds (the node count, the depth, the occurrences, the items of the list and of every instanced
node's picture, the push nesting, the picture nesting). The result of a merge does not depend on the order
of the edits because each node of it comes from one edit or the base.

**Emission** and the visitor and the damage are three consumers of one walk over a version's
occurrences, in draw order, with the placements composed the way a sink composes them. An instanced node
becomes a picture, interned once per target, so a symbol drawn a thousand times is one resource and a
thousand items; an origin table says which node each item came from, which is what a report is keyed by.

**Damage** is computed over occurrences in both versions: a node whose own properties changed damages its
whole subtree, a group whose children changed damages the children added and removed (and all of them if
their order changed), and an instance of a changed node is reached by the walk. Each shape occurrence's
bounds are its path's exact bounds mapped by the composed map, outset by the AA support and rounded outward; a
stroke occurrence's are SK10's.
Where bounds are unknowable (a glyph run named by a font, a 3D path, a map that cannot be applied) the
damage says unbounded. `tests/unit/test_diff.cpp` checks it against an oracle that shares none of its
structure: for random scenes and edits it requires every pixel whose ordered drawing records differ to lie
inside the damage.

**The store's total bytes** are bounded by `max_bytes`, accounted by a formula (`resource.h`) so the limit
means the same on every target.

Gaps that this design knows about (a font as an
opaque key, fixed picture paints, intersection-only clips, per-glyph maps, affine and 2D maps, the linear
cost of publish and diff, the granularity of a merge, single-rectangle damage, what is met at emission).

## Picking (normative; PK1 to PK13)

A pick answers "what is under this point" for the pixels a render draws, without a sink (`pick.h`). It places every shape of a
closed list under the maps the sinks place it under, flattens it as they do (the integer flattener at its default tolerance, so
that the polylines are the ones a sink fills) and decides the point against it with `shape-geometry`'s exact hit test
(`hit.h`, HT1 to HT6). It reads the list and the resources the list names and changes nothing, so any number of picks may run at
once on a closed list or a version.

**PK1 The point.** A 26.6 device point and a target map from the list's space to the device (a zero-filled map is the identity,
as a sink's target is). The center of pixel `(x, y)` is `(64 x + 32, 64 y + 32)`. The units are pixels, so a stroke's width in
the style's unit is the one a sink uses at a unit of 1.

**PK2 What is tested.** Each fill and stroke, in paint order. A fill's shape is a path, the glyphs of a run (from outlines, or
from a font by the route a raster sink takes, `glyph.h`: the windings of a run's glyphs add, AA2) or the plane (every point); a
stroke's region is its expansion, SK5: the body together with the aligned part where the clip part selects it. Under every clip
in force: every clip push not yet popped, in the list and in the lists of the instances that enclose the item, placed under the
maps in force where it was pushed (N9: a group's own clip, pushed before the group, applies to its content). A clip is a path or
a run under its rule or a union (CU1: the union over members of each member met with its inner clips, CI1). An instance is its
picture's items under the instance's map. A fill painted with a hatch draws the stroke of its lines (HX13), so its region is the
lines, trimmed to the fill's shape, and not the shape; it is listed as the fill it is. Paint, opacity, blend mode, soft mask, isolation and the antialias mode do not take
part (PK8): the region is the area of the shape.

**PK3 Three answers and an unknown.** Against a region a point is *inside*, *outside* or *on the boundary* (it lies exactly on an
edge, HT3; a caller that wants the closed region takes it as inside). An item whose region cannot be formed here (PK9) is
*undecided*. Regions combine soundly in this four-valued logic: an intersection is outside when any part is, else undecided when
any part is, else inside when all are inside, else on the boundary; a union is inside when any part is, else undecided when any
part is, else outside when all are, else on the boundary; a complement exchanges inside and outside. So an *inside* answer is a
point in the region and an *outside* one a point out of it, whatever the edges do; only the edges are conservative.

**PK4 The hits.** Every item whose answer is inside, on the boundary or undecided, **topmost first** (the reverse of paint
order). Each entry has its chain, the key of a report entry (`report.h`); `gshscene_pick_resolve` turns a chain into the node
and the instance path of a version, as `gshscene_report_resolve` does. **PK5** The list is in paint order (it is closed), so the
order is the sinks': a depth tie has been ordered by the close (N11) and the pick agrees. **PK6** An instance is entered through
its picture, under its map, with the clips and groups as they stand. **PK7** A placeholder draws nothing and is never hit.

**PK8 Visibility.** By default every fill and stroke is tested whatever its paint, so that a transparent shape is pickable (a hit
area). With `GSHSCENE_PICK_VISIBLE` a fill or stroke whose paint has alpha 0, and everything inside a group of opacity 0, is not.

**PK9 What is undecided.** A run from a font whose route a raster sink refuses or a glyph its provider could not make; a shape past the geometry's limits (a
coordinate that does not round into 26.6, more points than `max_points`). Each is listed as `UNDECIDED` with a reason and is never
skipped; a pick fails only for memory or an invalid argument, and then returns nothing.

**PK10 Exactness.** Everything is decided in integers, so a result is the same on every target and run, and for a pixel center off
every edge it is the answer of a sink's whole-or-nothing coverage (AA2): `shape-cpu`'s `test_render_pick` draws random lists with
no antialiasing and compares the topmost hit at every pixel center with the color there. **PK11** The allocator given serves the
result and the scratch; the memory is `O(clips + hits * depth)` plus the geometry of one item at a time. **PK12** `max_hits`
keeps the topmost entries and the total says how many there were.

**PK13 A context.** What a stroke's region is tested against (its outline, a hatch's lines, a run's centerline) is made from the item, the maps
above it and the target, never from the point. `gshscene_pick_context_create` holds a closed list and a target, and `gshscene_pick_context_pick`
keeps each such expansion under the item's chain, so the first pick at a stroke pays for it and every later pick only tests the point. The
answer is `gshscene_pick_list`'s, entry for entry. The kept outlines are bounded by a count of points (a default of 2^22, or the caller's); one
past what is left is expanded for the pick and dropped, as `gshscene_pick_list` does for every stroke. A refusal or an undecided stroke is kept
too, since it does not depend on the point either. The list and its resources must outlive the context and stay as they were.

What is left out: a pick does not know a sink's own choices (a clip's antialiased edge, a refused feature), and it asks a
region only about a point; a region against a rectangle is a different question.

## The sink contract (normative)

How a closed list and its resources are rendered by a backend the caller does not need to know
(AD-11, story 13a). It is written for every backend the family will have: the CPU reference
(shape-cpu), GPU sinks (Vulkan, WebGPU, WebGL), and writers whose target is a document (SVG and PDF
export, a plotter's or a machine's program). `sink.h` has the same text; tests, plants and the
conformance suite (`tests/sink_conformance.h`) cite the rules by number.

- **S1 Request.** A render is a `GSHSCENE_Render_Request`. The all-zero request with a closed list, a
  target and a report is a whole-frame, best-effort, uncancellable render, and `gshscene_sink_render`
  completes it in one call on every sink that can block (S13). Unknown flag bits and nonzero reserved
  bytes are `ERR_INVALID`.
- **S2 Sink.** A sink is made by `gshscene_sink_create` from an ops table and an implementation
  pointer; the caller holds a `GSHSCENE_Sink *` and does not know which sink it is. Capabilities are
  per sink and target (`gshscene_sink_caps`): what a sink draws depends on the target's kind, format
  and device, and the contract layer asks before every render.
- **S3 Job.** `GSHSCENE_Job` is the caller's storage. `begin` starts a render, `poll` observes it and
  never blocks, `wait` blocks until it completes (S13). The sink ends a job with
  `gshscene_job_complete`, which seals the report, releases the surface and calls `on_complete`
  exactly once, before the job reads as done. From `begin` until completion the target's surface
  belongs to the sink: a second `begin` on it, on the same sink, is `ERR_INVALID`, and at most
  `max_jobs` renders are in flight on one sink (`ERR_LIMIT`). A sink with no executor completes
  inside `begin`.
- **S4 Target.** A target describes the surface; the signature never names a raster. Its kind is a
  raster, a stream (a document a writer emits) or a reserved GPU kind (`ERR_UNSUPPORTED`). Its map
  takes list space to target units: pixels for a pixel kind, and for a stream the unit the target
  states. Extent, AA filter and damage are pixel-kind fields, zero for a kind with no pixels.
  Orientation and encoding belong to the sink: the map is always model to target with y down (AD-6),
  a sink whose framebuffer is y-up flips internally, and no caller ever flips; `blend_space` zero
  takes the surface's description (an undescribed raster, and a document, are sRGB), and `encoding`
  says whether the stored values are encoded by the sink or by hardware. A sink composes maps root to
  leaf, the target's last (AD-24). Inside a damage rectangle a render equals the whole render, and
  outside it nothing is touched. So whether an item is refused for one of the sink's own limits does
  not depend on the damage: a limit is met over what the whole render would draw of the item, and a
  damage-limited render refuses (or, under strict, stops at) the same items as the whole render.
- **S5 Report.** One report shape for every sink: `report.h`.
- **S6 Refusal and the planning pass.** A sink never drops an effect silently: an item is drawn as
  stated, drawn approximately with an `APPROXIMATED` entry, or skipped with a `REFUSED` entry. The
  contract layer walks the list and its pictures against the caps before calling the sink, and
  writes every refusal and approximation the caps decide and every depth tie; one predicate,
  `gshscene_caps_disposition`, decides for the plan and for the sink. A refused push or instance
  skips its block. Best effort returns `OK`. Strict refuses a planned refusal with `ERR_REFUSED`
  before the sink is called, so the target is untouched; a refusal found while drawing (a sink's
  resource limit) stops the render there, with the finished prefix in the target, and is
  `ERR_REFUSED` too. An approximation never fails a render.
- **S7 Cancel.** The token (`cancel.h`) is the caller's, set from any thread. The unit and the bound
  are the sink's, declared in its caps: between units (a check before the first unit and after each
  unit's progress call, so a token set during the progress call of unit k is seen before unit k + 1),
  or once before submission (a GPU sink). `cancel_work_bound` is the most work, in the measure the
  caps name, between two checks; the job counts it. A cancelled render returns `ERR_CANCELLED` with a
  prefix of paint order in the target and no half-built group.
- **S8 Conflation.** `GSHSCENE_TARGET_SEAMLESS` is refused with `ERR_REFUSED` before the sink is
  called, with or without strict, with one render-level entry (AD-29).
- **S9 Memory and static resources.** With `CALLER_MEMORY` the sink allocates nothing during the
  render, sizing it included, and takes its scratch from the workspace, whose exact need
  `gshscene_sink_workspace_bytes` gives. Less (or none) is `ERR_LIMIT` with the target untouched and
  no allocation at all: the summary states no need (`workspace_needed` 0), since a render does not
  allocate to measure it, and the failure's reason names the query, which gives it (the query is not
  a render and may allocate). A sink's `workspace_bytes` op, called with the flag, sizes the render
  inside the workspace without allocating and gives the exact need or, when it does not fit, a bound
  past it; called without (the query's second call), it may allocate. A sink without the capability
  refuses the flag. `prepare` uploads or caches a list's static resources by id until `evict` or destroy; the
  summary states the static bytes and the frame's peak scratch.
- **S10 Lifetime with work in flight.** The caller keeps the list, its resources, the target, the
  report, the workspace and the token alive and unmodified until the job completes. A sink keeps no
  reference past completion except what `prepare` gave it.
- **S11 Arithmetic.** The CPU reference's: shape-cpu (story 13b).
- **S12 Determinism.** A sink's output depends on the list, the target and the request only.
- **S13 Completion without blocking.** A sink whose caps lack `CAN_BLOCK` (a browser's main thread)
  returns `ERR_UNSUPPORTED` from `wait` and from the one-call render before anything is begun; its
  completion is seen by `poll` and `on_complete`.
- **S14 Thread affinity.** A sink whose caps say `THREAD_AFFINE` (a GL context) takes `begin`, `poll`
  of its jobs, `wait`, `readback`, `prepare`, `evict` and `destroy` only from its creating thread, and
  the contract refuses a call from another with `ERR_INVALID`. The token, lists, resources and
  versions are usable from any thread in every case. (The calling thread is told apart by the address
  of a `_Thread_local` byte that is never written: no global state.)
- **S15 Readback.** An optional copy of a completed render's pixels of the extent into a caller
  raster, so a test can hash a GPU's output.
- **S16 Geometry reaches a sink in model space.** The contract hands a sink model-space `double`
  geometry with curves intact; nothing in `sink.h` composes, flattens or rounds. A writer emits
  curves and dedupes resources by id. The planning pass composes maps to decide (a run from a font's
  route), and never hands composed geometry to a sink.
- **S20 Strokes** (strokes story S1; SK1 to SK14 above). A stroke reaches a sink by its centerline and style handles in
  model space: nothing in the contract expands, flattens or offsets it. A sink reads the style with
  `gshscene_resource_stroke_style`, decides each stroke with `gshscene_caps_disposition` (SK11) and skips by
  `gshscene_stroke_notice` (SK9), and a stroke of a glyph run only with `STROKE_RUNS`. A writer emits a native stroke as a stroke, deduped by the style's id, and expands
  only a stroke whose required features it lacks; a toolpath sink follows the centerline and refuses what its caps
  lack; a GPU sink later strokes natively within its tolerance or expands. A device width on a stream is in CSS pixels.
- **S22 Patterns** (PT1 to PT14 above). A pattern reaches a sink by handle, in a fill's or a stroke's paint, and a sink reads its
  cells with `gshscene_pattern_cell`, whether they overlap with `gshscene_pattern_overlaps`, and what draws nothing with
  `gshscene_pattern_notice`. A sink that draws patterns has `CAP_PATTERN`; without it the planning pass refuses every unit painted
  with one (`PATTERN`), writers and toolpath sinks included. The planning pass enters the tile: a unit in it that the sink refuses
  is reported with the chain `[... , i, j]` (`i` the unit painted with the pattern, `j` the unit in the tile) and refuses the
  unit painted with it, and `gshscene_caps_disposition` decides both, so a sink that asks it per unit gets the same answer. A
  writer keeps the pattern by handle and emits it, and its tile, once per resource id; a PDF writer writes a step larger than the
  cell by enlarging the written tile and a smaller one by instancing the neighbours the lattice order puts under it; a GPU sink
  caches a tile by the tile picture's id and drops it at release.
- **S17 Gradients** (color-paint story P1). A gradient reaches a sink by handle. A kind not in the caps'
  `gradient_kinds` is refused (`GRADIENT`), and ends its `gradient_extends` lacks (`GRADIENT_EXTEND`), by the planning
  pass, so strict fails before the sink is called; without
  `GRADIENT_SPACES` a stated interpolation space other than the target's is approximated; a palette stop the palette
  lacks refuses the fill; a gradient fill that draws nothing (G10, G11) is a `NOTICE`, which never fails a render. A
  sink converts the stops with `gshscene_gradient_resolve` once per gradient per render, by id, against the request's
  list's foreground and palette and the target's resolved space; a writer emits a gradient once per id.

**The test sink** (`dump_sink.h`) is the second backend AD-11 asks for, independent of shape-cpu. It
composites nothing: it writes a dump of every unit (a box per fill and clip: the resource's model
bounds through the composed map, in target units) and stamps one marker rectangle per drawn unit
into an RGBA8 raster (a group is gathered and stamped once at its pop, so an open group is never
stamped). Its caps, its completion (in-line, or deferred to a step the way an event loop turns), its
affinity, its cancel unit and its one resource limit (`max_extent`) are configuration, so that every
path of the contract is reachable. `tests/sink_conformance.h` runs the same tests against each of its
configurations now and against shape-cpu in 13b. A gradient fill's record carries ` grad=<id>`, and the first time a
render meets a gradient the sink writes its record (`R <id> <hash> space=<space> stops=N` and `r <offset> <r> <g> <b>
<a>` per resolved stop, the doubles' bits); a fill that draws nothing is an `X class=5` record and is not stamped. A
stroke's record is `K res=<kind>:<hash> style=<id> map=<hash> box=<x0> <y0> <x1> <y1> expand=<bits> outline=<hash>` (SK10's
box; `expand` the required features the caps do not emit, 0 for a native stroke; `outline` the hash of the stroke's
expansion at the canonical map, and for a run (ST10) the expansion of ST1's centerline, exactly as for a path, made in a
scratch of one MiB (its own for the centerline and its glyphs' outlines, carved only when the list holds a stroke of a run)
and recorded with no `Y` record and no hint entry, the notes of its glyphs reported once the expansion is made), and the first time a render meets a style, its record `Q <id> <hash>` with the style's dump fields
and a `d` line per dash, once per style per render as a writer emits one; strokes are stamped by their box as fills are.
Besides its default (every stroke feature native), the conformance suite runs it in a **writer-like** configuration
(`STROKE_EXPAND`; native: miter, round and bevel joins, every cap, a local width under any map, dashes per subpath:
SVG 1.1's set) and a **toolpath-like** one (no expansion; native: a round join, round and butt caps, a local width
under a similarity and a device width, dashes; every configuration says `STROKE_RUNS`, a writer emitting ST1's path as a
stroked path and a pen following it), and `tools/gen-sink-vectors.py` restates all three renders of one
stroke list, SK10's box (the outward rounding in exact rationals) and SK11's features included.
`tools/gen-sink-vectors.py` restates the report's
and the test sink's spellings, and `tests/fuzz/fuzz_render.c` drives requests through it: since strokes story S1 with
strokes of eight styles (width 0, a device hairline, odd dashes, miter-clip, arcs with dashes across subpaths, inside
and outside alignment) of squares and runs under anisotropic and singular maps, and sinks that expand, emit a writer's
or a toolpath's set or none, or lack the stroke kind; `tests/fuzz/fuzz_record.c` interns styles of every field, its
result class predicted from SK2 and its canonical form restated from SK3, and records strokes and stroke nodes.


## Glyphs through the waist (normative; story 14a, AD-5)

**The seam** (`glyph_provider.h`) is float-free: no floating type in it or in a suite header it includes,
so that `font` can include it from a `GFNT_` header; `make check-float-free` preprocesses it and refuses a
floating token in any suite header (and is seen to refuse a planted `double` in every run). A provider is an
integer-only ops table bound to a face: `face_info` (upem, axes, flags, the largest ppem it hints, the glyph
count, and the identity a writer needs to reference the font rather than outline it: the family and
PostScript names, with the face's index, coordinates and key), `glyph_outline` (the unhinted outline in 26.6
design units, y up, given to a model path through shape-geometry's fixed-point builder), `glyph_device_path`
(the fast tier: the y-down 26.6 device path relative to the whole-pixel origin, the hint status and the
advance), `glyph_box` (the design box), and optional `face_data` (the font's bytes). Ops may be called from
any thread at once. A GPU sink that keeps signed-distance or MSDF atlases takes the unhinted outline, not the
device path: a distance field is resampled at every size and hinting belongs to one size.

**The route** (`glyph.h`, `gshscene_glyph_route`) is decided from the run, its item's composed map (model to
target, AD-24) and the target's kind, in this order: an unbound face is refused (`FACE_UNBOUND`); a target
without pixels is general with no entry; a binding without the fast tier is general (`HINT_NO_PROGRAM`
unless the mode is `NONE`); a map `gshgeom_map_grid_aligned` rejects, or accepts with the y flip, is general
(`HINT_ROUTE` under `FONT` and `AUTO`, refused `HINT_STRICT_ROUTE` under `FONT_STRICT`, nothing under `NONE`); a device
ppem (the run's size times the map's scale, the product checked exact by Dekker's error term with
contraction off) that is not an integer in `[1, max_ppem]` is general likewise with `HINT_SIZE`; anything
else is the fast tier at that ppem and the snapped scale `round(ppem * 65536 / upem)`, half up, with
`HINT_NO_PROGRAM` when the face has no program. The planning pass writes the run-level entry and refuses a
run the route refuses before the sink is called, so a strict render leaves the target untouched; a sink
skips a refused run and never writes the run-level entry. A stream has no hinting and so no entry.

**The two routes.** General: the glyph's map is `map ∘ translate(x, y) ∘ design_to_model(size / upem)`
through the one composer, and the outline is rounded by `gshgeom_device_path_from_model` after the map.
Fast: the glyph's origin is rounded by AD-6's rule and split into a whole pixel and a fraction in `[0, 64)`;
the provider's path is relative to the whole pixel, which the sink adds as an exact integer. The provider's
unhinted points are normative: each 26.6 design point `(x, y)` of the outline, in order and with its verb,
becomes `(fx + gshgeom_scale_26_6(x, S, 0), fy + gshgeom_scale_26_6(y, S, 1))`. That is the general route
under the **snapped map** (`x' = (S / 65536) u + ox / 64`, `y' = -(S / 65536) v + oy / 64`) bit for bit, and
AD-5's gate is exactly that: with hinting off, `fast(map) == general(snap(map))`. `tests/unit/test_glyph.cpp`
compares the two paths element for element over every outline glyph of the test provider, ppem 8 to 72, a
2048-unit and a 1000-unit face, two instances and the fractions {0, 1, 16, 33, 63} on each axis (39,000
pairs); shape-cpu's gate compares the pixels.

**Per glyph** (D7): a provider's status makes a glyph-level `HINT_STATUS` entry with the glyph's index in
`second` (`HINT_PROGRAM_FAILED`, `HINT_WITH_ERRORS`, and `HINT_NO_PROGRAM` for a glyph the font does not hint
at this size on a face that has a program); a failing program under `FONT_STRICT`, a path past a limit, an
origin past 26.6 or a glyph the provider cannot give refuses that glyph (`HINT_PROGRAM_FAILED`,
`RESOURCE_LIMIT`, `GLYPH_UNAVAILABLE`), the rest of the run is drawn, and under render `STRICT` the render
stops at the item with the finished prefix. Mode `NONE` gives no `HINT_STATUS` entry.

**Caches** (D8, normative keys): an outline by `(face id, glyph)`; a device path by `(face id, glyph, ppem,
mode, version, fraction x, fraction y)`; never by run, so a reflowed paragraph's re-interned runs still hit.

**Damage** of a run from a bound face is what a pixel sink draws: the control boxes of the fast tier's
device paths, or each glyph's design box under its map, out by the AA support; an unbound face is
unbounded.

**The test sink** routes each run as the plan did, calls the provider by the route for every glyph, and
writes a `Y` record per glyph (the device path's hash, or the outline's and the glyph map's); a glyph's
provider paths take at most 64 KiB of the render's memory, so `CALLER_MEMORY` holds, and a glyph past it is
refused as the sink's own limit. `tests/glyph_test_provider.h` (installed with the conformance suite) is a
provider with no font file whose glyphs reach every path: ties, quadratics, cubics, a corrupt glyph, a failing
program, a program with errors, a glyph without instructions, a glyph of 3000 lines, and an axis.
`tools/gen-sink-vectors.py` restates the route, the snapped scale, the integer rounding, the test provider's
toy hinter and the records, and the conformance suite checks that every sink calls the provider by the route
and reports per D6 and D7.
