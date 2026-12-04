# Porting checklist

Every feature of the macOS original, from its README, to be ported. Ticked when it works on Windows and matches
the original. Part 1 (the first usable version) covers the items marked **[P1]**.

## Part 1 progress

- [x] Project setup: CMake, Qt 6, Direct3D 12 device and swap chain, Windows build in GitHub Actions
- [x] Design tokens (dark and light), style sheet from tokens, icon provider with Tabler Icons
- [x] Window layout: tool header, tool rail (one or two columns), canvas, Layers panel, status bar
- [x] Document model, undo/redo, `.comp` read/write, PNG/JPEG import, PNG export
- [x] Canvas: zoom, pan, fit, checkerboard, shadow (Qt painting)
- [x] GPU canvas with Qt RHI (Direct3D 12 on Windows, OpenGL on Linux): mipmapped downsampling, square pixels when zoomed in. Pixel grid from 800%. Still to do: tiles for documents larger than a GPU texture, Vulkan on Linux
- [x] New canvas panel with units, DPI, background and presets; File menu, drag and drop
- [x] Blend modes in Photoshop's order (CPU reference with formula tests; reference images from the original still to compare)
- [x] Layers panel: list with canvas-shaped thumbnails, folders (open/close), clipping indent, Ctrl/Shift multiple selection, drag and drop (onto a folder to nest), inline rename, eye swipe, blend mode with live preview, opacity (slider, scrub, field), search and type filter, footer, Layer menu (new, group, ungroup, move out, rename, hide, up/down, delete). Right-click menu, Alt-drag to duplicate, dragging several layers at once, and the mask, adjustment, filter and effects buttons are in
- [x] Move tool: move, scale (proportional; Shift frees, Alt from the center), rotate (Shift 15°), flip by dragging past the other side, snapping to the canvas and layers (Ctrl while dragging turns it off), Auto Select (Ctrl-click), Alt-drag and Alt-arrow duplicates, arrow-key nudges, digit keys for opacity, several layers or a folder together. The option bar: Auto Select, X/Y/W/H, ratio lock, Scale, angle, sampling, flips, Align. Free distort (Ctrl-drag a handle, Apply or Enter, Escape cancels). View › Show › Distances while dragging and with Ctrl held. Show Controls and Show Extras (Ctrl+H)
- [x] Brush and eraser with pressure (ported from `BrushStroke.swift`/`BrushPixels.c`): stroke-wide coverage (hard tips lighten, soft tips screen), the original's Gaussian falloff and dab spacing, Catmull-Rom smoothing of pointer samples, Smoothing (string), opacity cap, Anti-alias off as a pencil, painting past the layer's edges grows it (its mask too), 16-bit layers stay 16-bit, Shift-click straight lines, [ ] size, { } hardness, right-drag size/hardness, the circle cursor, tablet pressure for size and opacity, the option bar, refusal messages; only the touched part of the canvas is redrawn while painting. Foreground and background swatches with the original's Color Picker (saturation/brightness field, hue strip, new over current, RGB and hex, sampling from the canvas), D and X. Still to do: GPU coverage for very large brushes
- [x] Layer masks and clipping masks: add (footer button, Alt for black; Reveal All / Hide All in the menu), mask or pixels as the target from the thumbnails, Shift-click to turn a mask off, painting masks black or white (with the palette switching to black/white), Invert / Invert Mask (Ctrl+I), Delete Mask, folder masks, Create/Release Clipping Mask (Ctrl+Alt+G), the Layers panel's right-click menu. Unlinked masks keep their own placement, Alt-click views a mask alone, Alt-drag copies a mask, and Alt-click along the bottom edge of a row clips it or releases it
- [x] Selections (ported from `Selection.swift`): Rectangle and Ellipse Marquee (whole pixels, Shift squares once pressed again mid-drag, Space moves the box), Freehand and Polygonal Lasso (double-click, a click on the first corner or Enter closes; Backspace takes back a corner), New/Add/Subtract with Shift and Alt, dragging inside the selection moves its outline, arrow keys nudge it, marching ants, Select › All, Deselect, Inverse, Expand…, Contract…, Feather…, the option bar with Size and the Expand/Contract/Feather buttons, Delete clears the selected pixels (fills a mask with the background color), the Brush, Invert and new masks (Reveal/Hide Selection) limited to the selection, and the refusal for an empty selection. The Magic tool (Wand and Object), Color Range, Layer's Pixels, Mask's Black Areas, Ctrl-drag to move (Ctrl-Alt to copy) the selected pixels, the view scrolling along when a Marquee or a moved selection passes its edge, and the selection's size and feather in the status bar are in
- [x] Menus and keyboard shortcuts as in the original (Ctrl for Cmd, Alt for Option). Done: File › Open Recent (the last ten projects, gone files left out, Clear Menu); Edit › Cut, Copy (the layer whole without a selection), Copy Merged, Paste (back in place, or centered from other apps), Fill with Foreground/Background Color (Alt/Ctrl+Backspace), Clear Selection Pixels; Select › Layer's Pixels and Mask's Black Areas (and Ctrl-click on thumbnails, Shift adds, Alt subtracts); Image › Rotate Canvas 90° and Flip Canvas; Layer › Layer via Copy (Ctrl+J), Merge Down / Merge Layers / Merge Group (Ctrl+E), Flip Layer. Search Commands (Ctrl+Space) over every menu command and tool, ranked as the original ranks them. Image › Canvas Size (Ctrl+Alt+C), Image Size (Ctrl+Alt+I) and Trim. View › Show › Grid (Ctrl+') and Guides (Ctrl+;), Grid Settings…, Rulers (Ctrl+R), Snap (Ctrl+Shift+;), Snap To, Lock Guides (Ctrl+Alt+;), Clear Guides. Layer › Align and Distribute. Layer › Convert to 16-Bit / 8-Bit (dithered), and merges that keep 16 bits. Remappable shortcuts: Edit › Keyboard Shortcuts…

## All features of the original


### Layers

- [x] Layers and folders, with opacity and Photoshop's full set of blend modes in its order — a folder's opacity dims everything inside it
- [x] Layer masks: paint, fill, invert, blur and feather them anywhere on the canvas, past the layer's own pixels; link or unlink them to transform a mask on its own
- [x] Clipping masks and folder masks
- [x] Adjustment layers: Hue/Saturation, Levels, Curves, Exposure, Gradient Map, Grain, Black & White, Color Balance, Invert (Layer › New Adjustment Layer, the panel footer button, Edit Adjustment… and double-click; mask, opacity, blend mode, folders; saved as the original writes them)
- [x] Filter layers: Gaussian Blur, Motion Blur, Sharpen, Reduce Noise, Add Noise, Vignette, Bloom / Glow and Tonal Contrast, edited in the filter's panel
- [x] Filter layers: Progressive Blur and RGB Split, their line and center on the canvas
- [x] Filter layers: Lens Effects
- [x] Layer effects: Stroke, Drop Shadow, Color Overlay, Inner Shadow, Outer Glow and Inner Glow, editable at any time (rendered on the CPU with the flattened canvas for now; a GPU pass can follow)
- [x] Merge Down, Merge Layers and Merge Group (Ctrl+E)
- [x] Duplicate, rename inline, reorder and nest by drag and drop; Alt-drag to duplicate; a right-click menu in the Layers panel
- [x] Copy and paste whole layers and folders (Ctrl+C/Ctrl+V with no selection), within a project or between projects, or drag them between projects


### Transform

- [x] Non-destructive move, scale, rotate and flip — images keep their full resolution however small you make them
- [x] Free distort (Ctrl-drag a handle), with Shift to lock to an axis
- [x] Transform several layers, or a whole folder, together
- [x] Transform Selection (Ctrl+T with a selection): the selected pixels float with transform handles (distort too) and merge back into their layer on Apply, as one undo step
- [x] Snapping to canvas and layer edges and centers, with guides
- [x] Distances (View › Show › Distances): pixel gaps to the canvas edges and nearby layers while moving a layer, and to the layer under the pointer with Ctrl+ held
- [x] Exact values for position, size, scale and angle, stepped with the arrow keys
- [x] Flip Layer and Flip Canvas, horizontal and vertical
- [x] Align and Distribute layers to each other, the selection or the canvas, from the Move tool's bar or the Layer menu


### Selections

- [x] Rectangle and Ellipse Marquee, Freehand and Polygonal Lasso, and the Magic tool — Wand selects by color, Object traces whatever you click (Tab switches)
- [x] Select Subject (from the subject model, off the main thread), and Expand, Contract and Feather on any selection
- [x] Add to and subtract from selections, move the outline, or move and duplicate the pixels inside
- [x] Load a layer's pixels or a mask as a selection
- [x] Content-Aware Fill, which can also extend an image past its edges


### Painting and retouching

- [x] Brush with size, hardness, opacity and smoothing, in Paint or Erase mode (B and E), and Shift for straight lines
- [x] Pen pressure for the Brush's size and opacity, on a graphics tablet
- [x] Spot Healing Brush (content-aware)
- [x] Clone Stamp, aligned or not, sampling one layer or all of them
- [x] Blur tool, on pixels or masks (Liquify, Blur and Smudge)
- [x] Gradient tool and Shape tool (rectangles, rounded rectangles, ellipses and lines), which stay editable rather than being rasterized
- [x] Type tool (T): inline multiline editing in draggable, resizable paragraph boxes; font, size, color, alignment and spacing in the tool header; transform text and use it as a clipping mask. The font list has a search box and shows each face in its own style, trying the highlighted one on the text
- [x] Eyedropper and a full color picker


### Adjustments and filters

- [x] Camera Raw filter: light, color, curves, color mixer, color grading, detail, optics and geometry, in a panel beside the canvas; each section resets to its defaults from its header
- [x] Levels (histogram, handles, Auto, eyedroppers; Ctrl+L), Curves (Ctrl+M), Hue/Saturation (ranges, spectrum bands, eyedroppers, targeted drag, Colorize; Ctrl+U), Exposure, Gradient Map, Grain, Black & White, Color Balance and Invert, as panels beside the canvas with a live preview, inside the selection, 8- and 16-bit. Still to do: HDR layers
- [x] Gaussian Blur (Preserve Transparency) and Motion Blur that spread past a layer's edges and carry on past the canvas's
- [x] Sharpen, Add Noise (Uniform or Gaussian, Monochromatic), Vignette (also framing an empty layer), Bloom / Glow and Tonal Contrast
- [x] Reduce Noise, Dither (diffusion, ordered, halftone, Mac patterns and ASCII; chunky square or dot pixels; two colors), Scanlines and Lens Correction, using the original's own pixel code
- [x] Progressive Blur (Linear or Radial, its line dragged on the canvas, Shift for 45°) and RGB Split (Linear or Radial about a center clicked on the canvas, with Blur streaks)
- [x] Lens Effects (anamorphic flare, starburst, mist, prism and bokeh in round, hexagon, oval or cat's-eye shapes)
- [x] Volumetric Light (fog that thickens with distance, lit by a light you place, with the photo's own lights glowing into it and optional beams) and Rim Light (up to three colored lights behind the subject, with glow); the subject is the layer's transparency until the subject model is in
- [x] Subject and depth models (ONNX Runtime, BiRefNet and Depth Anything V2 Small, downloaded on first use, found off the main thread) for Rim Light and Volumetric Light; Volumetric Light's Extract Depth adds the depth as a layer
- [x] Remove Background (a layer mask from the subject model, Basic and Advanced with Refine, Contrast and Shift Edge)
- [x] Live previews, limited to the selection when there is one
- [x] Last Filter (Ctrl+Alt+F, as Photoshop on Windows) runs the last filter again with the same settings


### Canvas and files

- [x] Multiple projects in tabs: New Canvas opens a tab, Open Project its own (or shows it if open), a dot for unsaved changes, close buttons (not on the only blank tab), drag to reorder, "N more tabs" when they don't fit, Ctrl+Tab and Ctrl+Shift+Tab, Close Project (Ctrl+W) closes the tab, quitting asks about each unsaved project; images dropped on the strip open in new tabs or in the tab under them; layers dragged onto another tab are copied there (centered, one undo step), or onto the strip past the tabs into a new project the size of what they draw. View options, the grid and Auto Select are the person's, carried across tabs and launches (ToolDefaults).
- [x] Search Commands (Ctrl+Space): find every menu command and tool by name, as in Raycast or Obsidian, and run it with Return
- [x] Toggle Fullscreen (Ctrl+F): the canvas alone on black over the whole screen, with every panel put away; Ctrl+F or Esc brings them back. F fits the canvas in the window (Frame All), as Ctrl+0 does
- [x] Rulers (Ctrl+R), guides dragged from them, a layout grid with adjustable spacing and subdivisions, and Snap To for guides, grid, layers and document bounds (Grid Settings… with color, style and opacity, previewed live; Lock Guides, Clear Guides)
- [x] View › CMYK: Proof Colors (the canvas as printing through the profile would show it, on white paper) and Gamut Warning (what it can't print marked gray), each with a pill at the canvas's foot that turns it off; Profile lists the system's CMYK profiles and Load Profile… keeps a printer's. CMYK Photoshop files come in through their own profile, which is then chosen. The Layer Mask pill shows while a mask shows alone. Little CMS does the color management
- [x] Crop with snapping (Ctrl turns it off), ratios including 3:4, 9:16 and custom, and Alt for symmetric cropping; with a selection, the crop starts at it
- [x] Canvas Size, Image Size and Trim
- [x] The tool bar moves into two columns when the window is too short for one
- [x] A Navigator minimap in the canvas's corner from 300% zoom: the whole document in small with a box around the view; click or drag to move there (View › Navigator)
- [x] Sharp high-quality downsampling when zoomed out, and a pixel grid when zoomed in
- [x] Import JPEG, PNG, HEIC, TIFF, WebP, SVG, PDF (every page its own layer, at 300 DPI or fitted to the canvas), animated GIF (one layer whose frames show in a strip under the canvas, to play, paint on, duplicate, delete and retime), camera RAW (with a develop step first) and Photoshop PSD and PSB (8-bit RGB; not CMYK). Each Photoshop artboard opens in a tab of its own; folders, masks, blend modes, fill rectangles/ellipses, and simple horizontal text stay editable; other vectors and vertical text become pixels. A conversion report is shown before anything is applied. Done: JPEG, PNG, TIFF, WebP, SVG and PDF (pages as layers, 300 DPI or fitted), HEIC/HEIF and camera RAW (WIC on Windows, libheif/LibRaw on Linux; RAW opens a Develop dialog first: exposure, temperature, tint, Boost, noise reduction, lens correction, highlight recovery on a live preview, then Import or Camera Raw…; on Windows only exposure, white balance and Boost). PSD/PSB (8-bit RGB: layers, folders, masks, clipping, blend modes, opacity, artboards as tabs, conversion report; type, shapes and smart objects come in as pixels). Animated GIF layers (frames strip under the canvas: play, pick, paint each frame, duplicate, delete, one delay or each its own; saved as the original saves them). CMYK PSD converts to RGB (without its color profile, said in the report). Horizontal type stays editable text (font, size, color, tracking, leading, alignment, paragraph boxes, rotation), and filled rectangles, rounded rectangles and ellipses stay shape layers; vertical or warped type and other paths come in as pixels, as the report says
- [x] CMYK JPEGs and TIFFs come in through their own profile (or the chosen CMYK profile), which proofing and CMYK export then go back to (needs Qt 6.8, as the Windows build has)
- [x] HDR layers: OpenEXR (.exr) and Radiance (.hdr) files import with their light brighter than white kept, and projects with HDR layers (format version 13) open and save them as OpenEXR, kept through painting: unpainted pixels keep their light, painted ones take the paint, and a layer left with none past white becomes 16-bit. Export As › EXR (offered when there are HDR layers) merges in floats, keeping the light past white through moves, scaling, masks and blend modes, and writes it in linear light; adjustment layers work at 16 bits.
- [x] Movies (MP4, M4V, MOV) as layers: the first frame comes in, and a timeline under the canvas plays (with sound, or muted), scrubs and picks another frame (Select Movie Frame); right-click for Grab Frame (a still layer above) and Relink… when the file has moved. Through Qt Multimedia
- [x] Large documents: the memory budget scales with your computer (a quarter of its memory, 200–800 megapixels), and a Photoshop file too big to open has its layers cropped to the canvas instead, as the report says
- [x] Export As (Ctrl+Alt+Shift+S or Ctrl+Alt+Shift+W): JPEG (quality, background), PNG, TIFF (deflated, straight alpha), a one-page PDF at the print size and Channel Pack, scaled by size fields or 25–200%, with a live preview (Fit, zoom steps, drag, double-click for 100%) and the file size; it starts on the format last used. Animated GIF, layers as PNGs, RGB Split and a layered PSD (folders, masks, clipping, blend modes, 16 bits when a layer is; what changes is listed) are in. RGB or CMYK for JPEG, TIFF and PDF, through View › CMYK › Profile's profile (Load Profile… here too), embedded in the file. Still to do: EXR (it needs HDR layers)
- [x] Export PNG (Shift+Ctrl+E) and Export As (Shift+Alt+Ctrl+S, or Shift+Alt+Ctrl+W) for PNG, JPEG, a one-page PDF at the print size or, with a GIF layer, an animated GIF, scaled if you like, with a live preview, JPEG quality and file size; Channel Pack in Export As packs layers into a PNG's red, green, blue and alpha for game textures, and RGB Split's Split to Layers turns a layer back into those four; right-click layers in the Layers panel to export each as its own PNG, trimmed to its pixels; Copy Merged
- [x] Keep working while a project saves
- [x] Photoshop-style keyboard shortcuts throughout, remappable in Edit > Keyboard Shortcuts or Settings › Shortcuts (search, record, clear, conflict check, Restore Defaults; canvas keys stay fixed)
- [x] Drag a number's label to scrub its value, as in Photoshop
- [x] Automatic updates, signed and notarized, from a Stable (main) or Experimental (experimental branch) channel chosen in Settings: a Sparkle-style appcast per channel (Help › Check for Updates…, daily check), SHA-256 and Authenticode checks, Inno Setup installer from CI, code signing when the certificate secrets are set (docs/releasing.md)


### Works with AI agents

- [x] AI agents and scripts can build and edit projects directly: a `.comp` is a folder of PNG layers and a manifest, and an open project updates live as it's written. See [Writing Compositor projects](docs/writing-comp-files.md)
- [x] AI apps that speak MCP (ChatGPT, Claude, Claude Code) work in the open editor through `photoeditor-mcp`: projects, layers, text, shapes, painting, adjustments, masks, selections, GIF frames, menu commands, preview, export and save, in each project's normal undo history (docs/mcp.md)
- [x] Edit › Settings… (Ctrl+K, as Photoshop's Preferences): General (appearance, Allow MCP control, Connect for ChatGPT and Claude, Copy Setup for Claude Code), Shortcuts and Updates


## Beyond the original: vector work (plan: https://claude.ai/artifact/58WMATSnypHuFZs4MDGUup)

### Phase 1: paths and vector layers
- [x] Vector layers: Bézier paths with fills (solid, linear, radial) and strokes (width, caps, joins, dashes, inside/center/outside), drawn again sharp when scaled; saved in the manifest ("vector") beside their pixels, so older copies open them as pixels
- [x] Pen tool (P): click for corners, drag for curves, Alt breaks the handle, Shift 45°, click the first point to close, Enter finish, Escape cancel; adds to the selected path layer
- [x] Node tool (A): drag points, handles or the whole path; Shift adds to the selection; double-click a segment adds a point; Alt-click toggles corner and curve; Delete removes points
- [x] Vector masks (Layer › Vector Mask): a path masks the layer below, live and sharp, editable with the Node tool; enable/disable, release back to a path, rasterize into the pixel mask, delete
- [x] Select › Path (Ctrl+Enter) and Layer › New Path from Selection

### Phase 2: vector tools
- [x] Pencil (N): freehand lines fitted into a few smooth curves (Schneider's method), closed when they end at their start
- [x] Knife (K): a straight cut splits the selected path into two path layers
- [x] Photo | Vector workspaces (toolbar switch, View › Workspace, Ctrl+Alt+1/2): each shows its own tools; a tool's key from the other workspace switches to it
- [x] Appearance panel (Vector workspace): the path's fills and strokes as a stack, shown or hidden, added, reordered and removed; each a color, a linear or radial gradient (two colors, angle) with opacity; strokes with width, alignment, caps, joins and dashes
- [x] Layer › Path Operations: Unite, Subtract, Intersect, Exclude on the selected path layers (results fitted back into curves; corners stay corners), and Expand Stroke
- [x] Smart snapping for the Pen and Node tools: onto other points (any path, or the same path's), then each axis onto guides, the grid, the canvas and layers; a marker shows the snap (View › Snap turns it off)
- [x] View › Outline (Ctrl+Alt+Y): paths as thin lines over the rest

### Phase 3: vector files
- [x] Export As SVG, Illustrator (.ai, PDF-compatible), EPS (PostScript 3) and PDF with paths kept as paths: fills, gradients, strokes (inside/outside too), dashes, opacity and vector masks; everything else merged into embedded images in drawing order
- [x] SVG files open as paths: rectangles, circles, ellipses, lines, polylines, polygons and full path data (arcs too), fills, strokes, linear and radial gradients, opacity, style sheets (class, id, tag), transforms, `use`, groups as folders, clip paths as vector masks, embedded images as pixel layers, text drawn into pixels; a file it can't read comes in as pixels as before
- [x] Photoshop files keep paths: a filled path layer goes out as a shape layer (solid color fill with its path) and comes back as a path layer; vector masks go both ways (disabled ones too). Shape strokes from Photoshop are left out, as the report says
- [x] Artboards (Artboard tool O, Layer › Artboard): drag one out and the layers wholly inside it move in; drag it to move it with its content, drag its edges to resize; white or transparent background; named above its frame; New Artboard beside the last, Fit Canvas to Artboards; File › Export Artboards… writes each as its own PNG, JPEG, TIFF, PDF, SVG, Illustrator or EPS file (paths kept). Saved as folders with a frame, so older copies open them as folders

### Phase 4: more vector files and tools
- [x] PDF and Illustrator (.ai with its PDF part) open as paths: each page an artboard side by side; fills, strokes (caps, joins, dashes), opacity, RGB/gray/CMYK/Lab/ICC/spot colors, axial and radial shadings and shading patterns as gradients, clipping paths as vector masks, Illustrator layers (optional content) as folders (hidden ones hidden), images (JPEG, Flate, inline, soft masks) as pixel layers. Paths painted alike and apart are kept in one layer. Text isn't read as paths yet: each page with text keeps a hidden pixel copy under its paths, as the note after opening says. Old PostScript-only .ai files are refused with a reason
- [x] Text layers stay vector: scaled, they're drawn again at their new size (sharp, still editable, an edit keeps the scale); in SVG, PDF, Illustrator and EPS exports they're their letters' outlines, not pixels
- [x] Layer › Convert Text to Curves (Ctrl+Shift+O): the letters as a path layer, or a folder of them by color
- [x] Layer › Text on Path: a text layer and a path layer selected; the letters stand along the path's first line, placed by the text's alignment, as a new path layer (the text is hidden, to edit and set again)

- [x] Variable stroke width: Appearance panel width profiles (Uniform, Taper Both, Taper End, Taper Start, Bulge, Pinch); the Pencil records pen pressure as the stroke's own profile ("Custom"). Kept in the document; exported to SVG, PDF, Illustrator and EPS as filled outlines
- [x] Swatches and global colors (Library panel, Vector workspace): named colors kept with the document; click puts one on the selected path's fill, Alt-click on its stroke, else the foreground/background color. A global swatch (white corner) stays tied to its paths: Set to Foreground Color / Set to Selected Fill repaints every path using it, in one undo step; turned off or deleted, paths keep the color
- [x] Symbols: Layer › Symbol › Create Symbol (F8) makes a folder that is an instance; Place adds another; edit the layers inside any instance (recolor, reshape, add, remove) and the others follow, each where it sits; moving a whole instance changes only it; Detach turns one into a plain folder. Listed with their instance counts in the Library panel
- [x] Paths and text drawn at the screen's resolution when zoomed in: once the view settles, the visible part is drawn again with them sharp over the document's enlarged pixels
- [x] Pen and Node bar: fill and stroke on or off and their colors, stroke width, inside/center/outside, caps, joins, dashes; selected points' kind
- [x] Vector-mask thumbnail in the Layers panel (crossed out when disabled). Paths live as layers, as in Affinity, so there is no separate Paths panel

## Beyond the original: smart objects

- [x] Smart objects, as Photoshop's: Layer › Smart Objects › Convert to Smart Object (also in the layer's right-click menu) packs the selected layers (folders with their contents) into one layer holding a document of its own, cut to their pixels and effects; layers clipped to them clip to the smart object. Moving, scaling, turning and flipping never lose detail, and Image Size only rescales them. A badge marks the thumbnail; double-clicking it (or Edit Contents) opens the contents in a tab beside the project, and Ctrl+S there puts them back into the layer as one undo step (Save As writes a copy of the contents as a project). Duplicate Layer makes instances that share contents and all follow an edit; New Smart Object via Copy makes one with contents of its own. Replace Contents…, Export Contents…, Rasterize Layer, and File › Place Embedded… (images, PSD/PSB, PDF pages) are there too. Painting, filters on the pixels and distorting are refused with an explanation until rasterized; masks, effects, blend modes and clipped adjustment layers work on them as on any layer. Saved as a project inside the project (`images/<contents UUID>.comp`), up to 16 deep; older copies show the picture
- [ ] Smart filters (filters kept live on a smart object) and warping a smart object without rasterizing it
- [ ] Linked smart objects (contents in a file beside the project, updated when it changes)
