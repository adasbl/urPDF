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
- `PageTileGeometryTests.cpp` — visible and prefetched tile ranges, square and rectangular grids, partial tiles, overlap, and alignment with page overlays across rotations, fractional zoom, and asymmetric borders.
- `PageRenderViewTests.cpp` — render queue priorities, synchronized tile swaps during zoom and DPI changes, viewport restoration, stale results, cancellation, failure recovery, and opt-in diagnostics.
- `PageOverlayStateTests.cpp` — realized page overlay lifecycle: binding to a document/page/generation, waiting for bitmap and layout, retaining displayed raster geometry during replacement, resizing, clearing, recycling, and rejecting callbacks from earlier bindings.
- `PdfRenderScaleTests.cpp` — canonical render scale bucketing, cache reuse across equivalent DPI/zoom combinations, supersampling, book-view layout reduction, and quarter-turn dimension swaps.
- `PdfBitmapLimitsTests.cpp` — maximum bitmap dimension and total pixel limits, outward pixel rounding, canonical scale reduction for oversized pages, and thin-page edge cases.
- `PageBitmapCacheTests.cpp` — page, preview, and tile cache keys, LRU eviction, bitmap priorities, pending buffer lifetime, and memory limits under pressure.
- `ZoomScaleTests.cpp` — zoom preset stepping at range bounds and after float round trips, per-document base layout scale for standard and oversized sheets, and conversions between effective zoom and `ScrollViewer` zoom factor.
- `DocumentViewStateTests.cpp` — scroll anchor capture/restore, current-page calculation, view-state transition guards across tab switches and cancellations, and fit-to-page / fit-to-width zoom math.

**Document interaction and printing**
- `PageTextStateTests.cpp` — text hit-testing, word/line/multi-page selection ranges, UTF-16 copy formatting, selection edge-scroll speed, and per-page text cache lifecycle.
- `PageSearchTests.cpp` — search rectangle clipping, multi-rectangle union bounds, document search state lifecycle, out-of-order page results, match navigation/wrapping, and scroll centering across rotations and book view.
- `PageLinksStateTests.cpp` — link rectangle clipping, topmost overlapping hit-testing, and per-page link cache lifecycle.
- `ExternalUriPolicyTests.cpp` — allowed external URI scheme validation, whitespace trimming, and rejection of unsupported schemes, malformed URIs, and embedded null/control characters.
- `PageImagesStateTests.cpp` — image rectangle clipping, overlapping hit-testing, non-contiguous index lookup, and sanitized suggested export filenames.
- `DocumentContextMenuTests.cpp` — context menu item and separator visibility across empty, plain-page, text-selection, image, external/internal link, and file-path states, plus selection search-query formatting.
- `PrintLayoutTests.cpp` — file-output printer detection, print cancellation codes, page range parsing and deduplication, fit/centering at asymmetric printer DPI, actual-size clipping and oversized-page shrinking, paper-size matching, and raster band partitioning.

**Startup, windowing, settings, and concurrency**
- `ActivationArgumentsTests.cpp` — forwarded launch-argument parsing and relative-path detection (`Startup/ActivationArguments`), covering unpackaged and packaged command lines, Unicode and UNC paths, normalization, and rejection of relative paths or flags.
- `ActivationChannelTests.cpp` — single-instance Named Pipe activation channel (`Startup/ActivationChannel`): wire payload serialization and bounds validation, per-scope pipe naming, primary ownership exclusion, repeated sequential and concurrent client forwarding, and clean server restart.
- `WindowPlacementTests.cpp` — torn-out tab placement using restored bounds (screen edges, smaller monitors, negative coordinates, taskbar offsets, fallback sizes, large drag offsets) and fullscreen tracking plus fullscreen exit-hint layout and animation lifecycle.
- `BackdropAvailabilityTests.cpp` — Mica availability, transparency settings, and restoration of the saved backdrop preference.
- `AppSettingsTests.cpp` — settings defaults, persistence, legacy migration, multi-monitor window state tracking, JSON export/import validation, and schema versioning.
- `DefaultPdfViewerTests.cpp` — default PDF association detection (packaged AUMID and unpackaged ProgID/executable path), prompt gating, and Windows Default Apps settings URI generation.
- `SettingsBackdropGestureTests.cpp` covers matching pointer IDs, drags across the card boundary, cancellation, and reset when Settings closes.
- `SettingsNavigationTests.cpp` — settings category catalog integrity and breadcrumb navigation trail.
- `BackgroundWorkTests.cpp` — tracked background-work registration, shutdown draining, exception cleanup, and native resource release when callbacks are rejected or unexecuted.
- `DocumentOperationTests.cpp` — serialized per-document operation generations, obsolete-generation skipping, cross-document independence, and lock release after failures.

### `urPDF.RuntimeTests`

Native C++ tests that link against the same `vcpkg` MuPDF installation as the application. Restore the repository's NuGet packages for WIL and its `vcpkg` dependencies before building this project (see [`docs/building.md`](../docs/building.md)).

- `MuPdfRuntimeTests.cpp` — shared MuPDF resources and locks, `fz_context` ABI allocation-size compatibility with a guarded allocator, runtime lifetime, concurrent context cloning, transferring prepared contexts to workers, error recovery, and document/context cleanup on shutdown without executing queued UI callbacks.
- `MuPdfDocumentTests.cpp` — background document loading from paths with Polish/Unicode characters, open-error publication, independent temporary PDF lifetimes, and shutdown while a document is loading.
- `MuPdfSearchTests.cpp` — text search across single/multiple pages and lines, case-insensitive Unicode/Polish matching, rotated page coordinates, hit-buffer growth, error recovery, and cancellable background search.
- `PageTextTests.cpp` — reading-order text line extraction on cloned contexts, ligature splitting, shared page-space coordinates, and error recovery.
- `PageLinksTests.cpp` — external, explicit, and named internal link extraction on cloned contexts, rotated link bounds, and error recovery.
- `PageImagesTests.cpp` — image block detection in page space, rotated bounds, PNG encoding (RGB, CMYK, and soft-masked images), and error recovery.
- `PageRenderPlanTests.cpp` — full-page and tiled rendering, preview limits, mixed book spreads under memory pressure, DPI anchors, rotated bounds, and scale validation.
- `PdfTileRasterizerTests.cpp` — tile and full-page raster comparisons across scales, rotations, and tile sizes, display list and context reuse, concurrent document access, cancellation, and error recovery.
- `PrintRasterizerTests.cpp` — multi-page print rasterization and seamless band joining.
- `GdiPrintJobTests.cpp` — cancellation, error handling and cleanup using an in-memory device. The Microsoft Print to PDF regression runs `urPDF.PrintWorker.exe` beside the test DLL with a 60-second timeout. It prints two pages to a temporary path, allows up to 15 seconds for the spooler to release the file, then reopens it with MuPDF and checks both pages for visible content. If the Microsoft Print to PDF queue or driver is unavailable, the test logs `SKIP` and returns. VSTest counts this as a pass.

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

### Settings overlay regression checks

Use the unpackaged build with a PDF containing selectable text and a link. Repeat the backdrop checks with a narrow window and a maximized window.

1. Open Settings from the toolbar. Press Tab and Shift+Tab through the controls. Focus stays inside Settings. Press Esc and check that focus returns to the toolbar.
2. Open Settings again, enter Appearance, and press Esc. The entire overlay closes. Reopen it and verify that the home page appears.
3. Expand the theme list in Appearance. The first Esc closes only the list. The next Esc closes Settings.
4. Enter a category and use Back. The first Back returns home. The second closes Settings. Repeat with Alt+Left.
5. Click blank space inside the card, drag from the card to the backdrop, then drag from the backdrop onto the card. Settings stays open in all three cases. Right-clicking the backdrop also leaves it open.
6. Click or tap the backdrop over a PDF link. Settings closes without activating the link. Repeat with a pen if available.
7. Select PDF text, open Settings and dismiss it with Esc. The selection remains visible. Repeat with a backdrop click. Press Esc again in the document to clear the selection.
8. With Settings open, press F11 and verify that the window stays in its current presentation mode. After dismissing Settings, F11 works again.

## Optional renderer benchmark (interactive Windows desktop)

`Measure-Render.ps1` measures page loading, tile coverage, scrolling, and memory use. Build the [unpackaged Release x64 app](../docs/building.md#2-build-the-application) with `/p:RenderBenchmark=true` and close all urPDF windows.

From the repository root, copy a large PDF to `out\sheet.pdf` and save this example as `out\matrix.csv`. Set `monitor` to your starting display. For the DPI check, set `otherX` and `otherY` to physical desktop coordinates on a second monitor with different scaling. Omit the `dpi-1` row for a single monitor.

```csv
id,pdf,zoom,width,height,adaptive,ring,threshold,preview,overlap,fail,pressure,windowW,windowH,monitor,mode,positions,otherX,otherY
sheet-1,out\sheet.pdf,4000,512,512,0,1,16,4,0,0,0,1360,820,\\.\DISPLAY1,route,0,,
dpi-1,out\sheet.pdf,3000,512,512,0,1,16,4,0,0,0,1360,820,\\.\DISPLAY1,dpi,0,12,12
```

Use a new output directory for each run. Python is required only for the optional summary and its tests. Both use the Python 3 standard library.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\Measure-Render.ps1 -Matrix out\matrix.csv -Output out\run
python tests\summarize_render.py out\run
python -B tests\test_summarize_render.py
```

## Build outputs

Keep test build outputs, logs, and benchmark results in the ignored `out\` directory. Commit test sources, project files, and this README; do not commit generated DLL, PDB, or object files.
