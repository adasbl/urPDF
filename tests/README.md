# Tests

urPDF includes native C++ unit and runtime test suites, a PowerShell settings integration script, and interactive UI Automation smoke scripts.

## Requirements

The native test projects match the application toolchain:

- Visual Studio 2026 with the **Desktop development with C++** workload (toolset `v145`).
- Windows SDK `10.0.26100.0`.
- C++20.

## Test suites

### `urPDF.UnitTests`

Pure native C++ unit tests using the Microsoft Native Unit Test Framework. They run without starting the WinUI application or loading MuPDF, and `vcpkg` integration is explicitly disabled for this project so local `vcpkg` installations do not affect them.

**Geometry, layout, and rendering scale**
- `PageCoordinateGeometryTests.cpp` — coordinate input contract: separate coordinate spaces, offset page/pixmap bounds, bitmap-size consistency, measured inner DIPs, asymmetric border/padding insets, `Uniform` margins and edges, and rejection of invalid geometry and noninvertible transforms.
- `PageCoordinateMappingTests.cpp` — bidirectional PDF/element point and rectangle conversions across all quarter turns, negative and rounded pixmap origins, raster translations, four-corner bounds under shear, `Uniform` margins, DPI/zoom independence in local DIPs, outside points, and invalid inputs (`1e-9` tolerance for point and quarter-turn rectangle comparisons).
- `PageLayoutGeometryTests.cpp` — pure layout math shared with the WinUI `PdfPageLayout` adapter: page scaling, alignment, row spacing, mixed page sizes, rotated dimensions, book-view rows, zoom, horizontal scrolling, centered content, and capturing/restoring view anchors across column changes.
- `PageTileGeometryTests.cpp` — visible and prefetched tile ranges, scrolling, fractional zoom at large offsets, book spreads, Uniform margins, rotated raster origins, preview rounding, overlap and partial edge tiles for square and rectangular grids. Placement tests check padding, mismatched buffers and alignment with the overlay mapping at fractional zoom.
- `PageRenderViewTests.cpp` — exercises the view planner and single-job queue with controlled completions. Covers cached and newly rendered previews, center-first ordering, horizontal panning, grid changes, stale generations, tab switches, memory pressure, failure recovery and releasing the pending tile buffer before scheduling more work. Zoom and DPI tests cover synchronized visible tiles across pages, prefetch promotion, preview replacement, cancellation, the fixed deadline and retries after releasing the previous images.
- `PageOverlayStateTests.cpp` — realized page overlay lifecycle: binding to a document/page/generation, waiting for bitmap and layout, retaining displayed raster geometry during replacement, resizing, clearing, recycling, and rejecting callbacks from earlier bindings.
- `PdfRenderScaleTests.cpp` — canonical render scale bucketing, cache reuse across equivalent DPI/zoom combinations, supersampling, book-view layout reduction, and quarter-turn dimension swaps.
- `PdfBitmapLimitsTests.cpp` — maximum bitmap dimension and total pixel limits, outward pixel rounding, canonical scale reduction for oversized pages, and thin-page edge cases.
- `PageBitmapCacheTests.cpp` — checks the shared 256 MiB bitmap budget using synthetic byte counts, exact page/preview/tile keys including both nominal dimensions, independent buffer limits on each axis, priority and LRU ordering, admission under pressure, document clearing, overlap and partial tiles. The pending tile reservation survives publication and is released when the last result reference expires. `PageRenderController::GetMemoryMetrics()` reports cache usage, estimated pending buffer sizes, the active session's cached display list count, process working set and private bytes separately.
- `ZoomScaleTests.cpp` — zoom preset stepping at range bounds and after float round trips, per-document base layout scale for standard and oversized sheets, and conversions between effective zoom and `ScrollViewer` zoom factor.
- `DocumentViewStateTests.cpp` — scroll anchor capture/restore, current-page calculation, view-state transition guards across tab switches and cancellations, and fit-to-page / fit-to-width zoom math.

**Document interaction and printing**
- `PageTextStateTests.cpp` — text hit-testing, word/line/multi-page selection ranges, UTF-16 copy formatting, selection edge-scroll speed, and per-page text cache lifecycle.
- `PageSearchTests.cpp` — search rectangle clipping, multi-rectangle union bounds, document search state lifecycle, out-of-order page results, match navigation/wrapping, and scroll centering across rotations and book view.
- `PageLinksStateTests.cpp` — link rectangle clipping, topmost overlapping hit-testing, and per-page link cache lifecycle.
- `ExternalUriPolicyTests.cpp` — allowed external URI scheme validation, whitespace trimming, and rejection of unsupported schemes, malformed URIs, and embedded null/control characters.
- `PageImagesStateTests.cpp` — image rectangle clipping, overlapping hit-testing, non-contiguous index lookup, and sanitized suggested export filenames.
- `DocumentContextMenuTests.cpp` — context menu item and separator visibility across empty, plain-page, text-selection, image, external/internal link, and file-path states, plus selection search-query formatting.
- `PrintLayoutTests.cpp` — page range parsing and deduplication, fit/centering at asymmetric printer DPI, actual-size clipping and oversized-page shrinking, paper-size matching, and raster band partitioning.

**Startup, windowing, settings, and concurrency**
- `ActivationArgumentsTests.cpp` — forwarded launch-argument parsing and relative-path detection (`Startup/ActivationArguments`), covering unpackaged and packaged command lines, Unicode and UNC paths, normalization, and rejection of relative paths or flags.
- `ActivationChannelTests.cpp` — single-instance Named Pipe activation channel (`Startup/ActivationChannel`): wire payload serialization and bounds validation, per-scope pipe naming, primary ownership exclusion, repeated sequential and concurrent client forwarding, and clean server restart.
- `WindowPlacementTests.cpp` — torn-out tab placement using restored bounds (screen edges, smaller monitors, negative coordinates, taskbar offsets, fallback sizes, large drag offsets) and fullscreen tracking plus fullscreen exit-hint layout and animation lifecycle.
- `AppSettingsTests.cpp` — settings defaults, persistence, legacy migration, multi-monitor window state tracking, JSON export/import validation, and schema versioning.
- `DefaultPdfViewerTests.cpp` — default PDF association detection (packaged AUMID and unpackaged ProgID/executable path), prompt gating, and Windows Default Apps settings URI generation.
- `SettingsNavigationTests.cpp` — settings category catalog integrity and breadcrumb navigation trail.
- `BackgroundWorkTests.cpp` — tracked background-work registration, shutdown draining, exception cleanup, and native resource release when callbacks are rejected or unexecuted.
- `DocumentOperationTests.cpp` — serialized per-document operation generations, obsolete-generation skipping, cross-document independence, and lock release after failures.

### `urPDF.RuntimeTests`

Native C++ tests that link against the same `vcpkg` MuPDF installation as the application. Restore the repository's `vcpkg` dependencies before building this project (see [`docs/building.md`](../docs/building.md)).

- `MuPdfRuntimeTests.cpp` — shared MuPDF resources and locks, runtime lifetime, concurrent context cloning, transferring prepared contexts to workers, error recovery, and document/context cleanup on shutdown without executing queued UI callbacks.
- `MuPdfDocumentTests.cpp` — background document loading from paths with Polish/Unicode characters, open-error publication, and shutdown while a document is loading.
- `MuPdfSearchTests.cpp` — text search across single/multiple pages and lines, case-insensitive Unicode/Polish matching, rotated page coordinates, hit-buffer growth, error recovery, and cancellable background search.
- `PageTextTests.cpp` — reading-order text line extraction on cloned contexts, ligature splitting, shared page-space coordinates, and error recovery.
- `PageLinksTests.cpp` — external, explicit, and named internal link extraction on cloned contexts, rotated link bounds, and error recovery.
- `PageImagesTests.cpp` — image block detection in page space, rotated bounds, PNG encoding (RGB, CMYK, and soft-masked images), and error recovery.
- `PrintRasterizerTests.cpp` — multi-page print rasterization and band joining. `TileBoundaryPdf.h` generates a deterministic 896 × 768 pt PDF entirely in memory. At 72 dpi, strokes, text and a four-color image cross 512 px tile boundaries. The test compares two bands with the full raster, allowing small antialiasing differences on diagonal strokes. No external PDF files are required.
- `PdfTileRasterizerTests.cpp` — reassembles 512 px tiles from a single display list at 1, 1.375 and 2 px/pt for all four quarter turns. For 512 x 256, 256 x 512, 1024 x 512 and 511 x 257 px tiles, it compares only the content inside each tile at 1.375 px/pt across all rotations with 0 and 1 px overlap. Also checks transparent fill over white, partial tiles, invalid requests, stale generations, cancellation, context reuse and list lifetime across eviction. Concurrent tests cover replay while the document is locked and access to search, links and PNG export while the tile context is in use. On MuPDF 1.26.10, fewer than 0.56% of pixels differed from direct full-page rendering. The test requires fewer than 1% and identical alpha. Only diagonal antialiasing (measured peak 35, limit 36 per color channel) and a one-pixel sampling difference at the internal edges of the enlarged 2×2 image are allowed. At their intersection the test compares stroke coverage across the two possible background colors.

## Running unit and runtime tests

### Visual Studio

1. Open `urPDF.slnx`.
2. Select `Debug | x64`.
3. Build `urPDF.UnitTests` and `urPDF.RuntimeTests` in Solution Explorer.
4. Open **Test > Test Explorer** and choose **Run All Tests**.

### Command line

From a Developer Command Prompt for Visual Studio in the repository root:

```bat
:: Build both test suites in parallel (same aggregate project used in CI)
msbuild tests\urPDF.Tests.proj /m /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false

:: Or build individually
msbuild tests\urPDF.UnitTests.vcxproj /p:Configuration=Debug /p:Platform=x64
msbuild tests\urPDF.RuntimeTests.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false

:: Run with vstest.console
vstest.console out\unit-tests\x64\Debug\urPDF.UnitTests.dll out\runtime-tests\x64\Debug\urPDF.RuntimeTests.dll /Platform:x64
```

Omit `/p:VcpkgManifestInstall=false` if you have not restored `vcpkg` dependencies yet and want MSBuild to install them automatically.

## Window settings integration tests

`WindowSettings.Integration.ps1` exercises window-state persistence, legacy settings migration, and `--export-settings` / `--import-settings` against an unpackaged build. Close every running urPDF instance first; the script backs up and restores `%LOCALAPPDATA%\urPDF\settings.json`.

```powershell
powershell -ExecutionPolicy Bypass -File tests\WindowSettings.Integration.ps1 -Executable out\msi\x64\Debug\bin\urPDF.exe
```

## Smoke tests

The `smoke` folder contains PowerShell scripts that start the unpackaged (MSI) Debug build (`out\msi\x64\Debug\bin\urPDF.exe`) and verify behavior through UI Automation. Pass `-Executable` to test another build. Close every running urPDF instance first, because a running instance receives activations. The scripts restore any user settings they change and print a PASS/FAIL summary table.

- `ActivationSmoke.ps1` — launches urPDF the way File Explorer does: CLI settings commands, the *Open files from File Explorer in an existing window* setting, redirection to the running instance, busy windows, relative and Unicode paths, and simulated MuPDF initialization failures via `URPDF_SIMULATE_MUPDF_INIT_FAILURE` (read by Debug builds only).
- `DragSmoke.ps1` — drags tabs with the real mouse: reordering, tear-out of PDF and empty tabs, moving tabs between windows, verifying `Esc` cancellation, checking DPI-scaled tab widths, and verifying normal/maximized tear-out placement near screen edges. With `-CheckPresentation`, it also samples desktop frames when torn-out windows appear to catch black startup frames and verify that tearing out the last tab closes the source window.

```powershell
powershell -ExecutionPolicy Bypass -File tests\smoke\ActivationSmoke.ps1
powershell -ExecutionPolicy Bypass -File tests\smoke\DragSmoke.ps1
powershell -ExecutionPolicy Bypass -File tests\smoke\DragSmoke.ps1 -CheckPresentation
```

The smoke scripts take over the mouse/keyboard and require an interactive desktop session, so they do not run in CI.

### Tiled rendering checks in the desktop app

Record the same text and lines at 96 and 144 DPI while zooming from a single bitmap to tiles and between tiled scales. After the gesture settles, check that the previous image stays visible until all visible details change together. Ignore unfinished prefetch. Pan during the wait and check that newly visible tiles take priority without extending the 250 ms deadline. Under memory pressure or on timeout, expect available details over the preview and progressive completion.

1. Open a large sheet, fit the page, then zoom to 100%. Pan horizontally and vertically, revisit an area and rotate. The preview should remain visible while details arrive. Fit again and check that all detail images disappear.
2. Open a mixed A4/A0 document in book view. Check that the ordinary page remains sharp while the other page loads tiles. Move the tab to a new window and between monitors with different DPI settings. Check the restored page, offset and zoom.
3. At high zoom, search for a word crossing a tile edge, select text and an image, and follow an internal link. Repeat at fractional zoom. Compare the overlays with the page before and after the detail layer settles.
4. Inspect `PageRenderController::GetMemoryMetrics()` during repeated scrolling. Only visible tiles should have active images. The pool holds at most 32 images without sources per window. Prefetch belongs only in the cache.

### Optional renderer benchmark (interactive Windows desktop)

Build the [unpackaged Release x64 app](../docs/building.md#2-build-the-application) with `/p:RenderBenchmark=true`.
The script defaults to `out\msi-benchmark\x64\Release\bin\urPDF.exe`. The benchmark has its own
binary and intermediate directories. Store/MSIX builds reject the benchmark flag.
This build uses `%LOCALAPPDATA%\urPDF-RenderBenchmark` for settings. Run the script in a separate
PowerShell process with no other urPDF windows. It opens and closes real windows and replaces
only the benchmark settings. If you previously built a benchmark in `out\msi`, rebuild the
ordinary unpackaged app once before using that older output.

Provide one row per new process. Use a unique id ending in the repetition number, an existing
PDF, the monitor device name and physical window dimensions. Zoom is in thousandths (0 keeps
the initial fit). Save this as `out\matrix.csv` after adjusting the file and monitor.

```csv
id,pdf,zoom,width,height,adaptive,ring,threshold,preview,overlap,fail,pressure,windowW,windowH,monitor,mode,positions
sheet-1,out\sheet.pdf,4000,512,512,0,1,16,4,0,0,0,1360,820,\\.\DISPLAY1,route,0
```

```powershell
powershell -NoProfile -File tests\Measure-Render.ps1 -Matrix out\matrix.csv -Output out\run
python tests\summarize_render.py out\run
```

Use `open` for a working set sample about 1.5 s after attachment, `route` for two viewport
steps, a diagonal sweep and return, `stress` for eight sweeps, `book` for the book layout,
`rotate` for spread and edge snapshots, `zoom` for repeated scale changes and resizing, and
`dpi` for a round trip to physical coordinates `otherX,otherY` on a second monitor,
`edge` for opposing corners, `close` for shutdown during a jump and `shots` for local screenshots at semicolon-separated vertical percentages (0 keeps the origin).
Keep private PDFs, screenshots and input paths outside version control.
Compare fixed sizes with `adaptive=1`, ring and overlap 0/1, threshold 8/16 and preview 2/4
in Mi pixels. `fail=1` rejects the first tile submission and `pressure=1` limits the LRU to 20 MiB.

- `views.csv` samples XAML source bindings, exact visible keys, memory and cumulative cache
  counters per UI pass. Times start at document open or a changed target, including zoom debounce.
  A negative time is unavailable. The first tile can be a cache hit. `swap` is 0 for progressive,
  1 for waiting, 2 for complete and 3 for partial. Missing pixels cover clipped target tiles
  once the grid exists. Missing bases are counted separately.
  `uncachedSlotBytes` and `uncachedTileBytes` count bitmap buffers held by retained page slots
  and active tile images whose keys are absent from the LRU. The summary reports the maximum
  of their sum with cache bytes in a single sample as `liveBitmapBytes`. Pending work buffers,
  XAML compositor resources and process memory are separate. Under pressure, each visible
  page gets an equal share of the base budget. When a normal preview would exceed that share,
  its pixel limit falls to half the share to leave room for details at the target scale.
- `jobs.csv` records full pages (0), previews (1) and tiles (2). Outside pixels are measured
  against the viewport at submission, including work discarded later. Worker queue time includes
  context acquisition and any wait for the document lock. Only the first tile records the
  display list under that lock. Subsequent tiles reuse the page context without locking the document. Copy time includes the transfer to XAML bitmap storage. Cache hits count
  lookups, including repeated passes for the same key.
- `frames.csv` records CompositionTarget callbacks. The summary uses the nearest-rank 95th
  percentile during the diagonal sweep and counts gaps over 33.33 ms. This measures UI pacing.
  `runs.csv` and `summary.csv` retain failed and interrupted counts.

### Tile defaults from the December 2026 measurements

Keep 512 × 512 px, one prefetch ring, zero overlap, a 4 Mi-pixel preview and the 16 Mi-pixel
activation threshold. Keep the 250 ms fallback for visible swaps. No adaptive grid is enabled.
Release x64, MuPDF 1.26.10, Ryzen 5 7535U, 16 GiB RAM. Each row below pools five fresh processes
for each of three layouts (A4, A0, long sheet) at 400%, 2160 × 1186 px and 144 DPI.
Opening and movement times are medians to full visible XAML coverage. The cache column is
the largest sampled LRU size for the entire route. These grid comparisons preceded the
optimization that skips redundant view changes during open.

| Grid | Ring | Open ms | Right ms | Down ms | Return ms | Incomplete diagonal views / 360 | Cache MiB |
|---|---:|---:|---:|---:|---:|---:|---:|
| 256 × 256 | 0 | 320.4 | 62.6 | 77.8 | 2.35 | 60 | 104.5 |
| 512 × 512 | 0 | 271.5 | 43.1 | 31.8 | 0.61 | 32 | 111.7 |
| 1024 × 1024 | 0 | 272.6 | 40.4 | 30.2 | 0.36 | 16 | 127.7 |
| 1024 × 256 | 0 | 251.9 | 39.4 | 54.1 | 0.66 | 12 | 110.7 |
| 256 × 1024 | 0 | 288.0 | 54.9 | 29.1 | 1.03 | 26 | 119.7 |
| Adaptive | 0 | 286.4 | 43.8 | 55.2 | 0.72 | 11 | 110.7 |
| 512 × 512 | 1 | 267.8 | 35.3 | 21.8 | 0.73 | 0 | 146.7 |
| 1024 × 1024 | 1 | 275.3 | 30.1 | 0.43 | 0.39 | 0 | 195.7 |
| 1024 × 256 | 1 | 276.7 | 30.6 | 47.1 | 0.83 | 0 | 146.7 |

All 135 routes finished at the original position. Three individual axis steps without prefetch
were superseded before full coverage and excluded from step medians. A diagonal view counts
as incomplete when a newer destination arrives before all its tiles. The 1024 px square
improved vertical steps but used 255 MiB in book view and took 5.59 ms on return versus
205 MiB and 0.91 ms for the 512 px square. Adaptive resizing caused 40 extra submissions on
the first narrower view where the fixed grid reused every tile.

At 200% on A4, lowering the threshold to 8 Mi pixels saved cache space but increased median
full coverage from 243 to 269 ms. On A0, a 2 Mi-pixel preview reached coverage sooner in
one five-run series (264 vs 300 ms). Keeping 4 Mi pixels preserves 1714 × 2423 instead of
1192 × 1685 while waiting or recovering from an error. One pixel of overlap changed color
sampling along an image edge. Neither setting showed a visible gap. Keep private source documents and raw captures local.

## Build outputs

All test build outputs, logs, and temporary results go to the ignored `out\` directory. Commit test sources, project files, and this README; do not commit generated DLL, PDB, or object files.
