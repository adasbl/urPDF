# Building urPDF from Source

This guide covers setting up the build environment, building both packaging variants of urPDF, and running the test suites. For installer packaging and publishing releases, see [releasing.md](releasing.md).

## Prerequisites

- **OS:** Windows 10 version 1809 (build 17763) or later (Windows 11 recommended).
- **Visual Studio 2026** (v18.x) with the **Desktop development with C++** workload, including the **`v145`** MSVC toolset.
- **Windows SDK `10.0.26100.0`** (the project uses C++20).
- **NuGet** package restore (built into Visual Studio, or `nuget.exe` for command-line builds).
- **vcpkg** — MuPDF (`libmupdf` `1.28.7`) is managed in manifest mode via [`vcpkg.json`](../vcpkg.json).
  - The MSBuild project resolves `vcpkg` from the `VcpkgRoot` MSBuild property, the `VCPKG_ROOT` environment variable, or `C:\vcpkg\` automatically.
  - To match CI exactly, check out `microsoft/vcpkg` at the `builtin-baseline` commit listed in [`vcpkg.json`](../vcpkg.json) and run `bootstrap-vcpkg.bat`.
  - `urPDF` imports [`MuPdf.props`](../MuPdf.props) directly. `urPDF.RuntimeTests` and `urPDF.PrintWorker` import it through [`RuntimeBuild.props`](../tests/RuntimeBuild.props). All three projects mirror the `PRIVATE` `FZ_ENABLE_*=0` compile definitions from the pinned `libmupdf` port (notably `FZ_ENABLE_ICC=0`, which affects `fz_context` layout). When updating [`vcpkg.json`](../vcpkg.json), re-check `ports/libmupdf/CMakeLists.txt` in vcpkg and perform a clean rebuild.
- **.NET SDK** *(optional)* — only needed to build the WiX 7 MSI installer ([`installer/urPDF.wixproj`](../installer/urPDF.wixproj)).

## Solution and platforms

Open [`urPDF.slnx`](../urPDF.slnx), which contains:

- `urPDF` — main WinUI 3 / C++20 application ([`urPDF/urPDF.vcxproj`](../urPDF/urPDF.vcxproj)).
- `urPDF.UnitTests` — pure C++ unit tests without WinUI or MuPDF.
- `urPDF.RuntimeTests` — MuPDF-backed runtime tests.

Project configurations exist for `x64`, `ARM64`, and `Win32` (`x86`) in `Debug` and `Release`. **Recommended and CI-tested configuration:** `Debug | x64` for development and `Release | x64` for production builds.

## Build variants

`urPDF.vcxproj` supports two packaging variants controlled by the `WindowsPackageType` MSBuild property:

| Variant | MSBuild properties | Windows App SDK | Output directory |
| --- | --- | --- | --- |
| **Store / MSIX** *(default)* | `WindowsPackageType=MSIX` (default), `AppxPackage=true` | Framework package | `out\store\<Platform>\<Configuration>\bin\` |
| **Unpackaged / MSI** | `WindowsPackageType=None`, `AppxPackage=false` | Self-contained (`WindowsAppSDKSelfContained=true`) | `out\msi\<Platform>\<Configuration>\bin\` |

Use the **Unpackaged / MSI** variant when building the MSI installer or running local PowerShell integration and smoke tests.

## Building in Visual Studio

1. Ensure `vcpkg` is installed (for example in `C:\vcpkg` or via `VCPKG_ROOT`) and NuGet package restore is enabled.
2. Open [`urPDF.slnx`](../urPDF.slnx) in Visual Studio 2026.
3. Select `Debug | x64` (or `Release | x64`).
4. Build the `urPDF` project. On the first build, `vcpkg` automatically installs `libmupdf` into `vcpkg_installed\`.

## Building from the command line

Run the following commands from a **Developer PowerShell for Visual Studio 2026** (or any PowerShell session with `msbuild` and `nuget` on `PATH`) in the repository root.

### 1. Restore dependencies

Restore `vcpkg` dependencies (`libmupdf`):

```powershell
& "$env:VCPKG_ROOT\vcpkg.exe" install --triplet x64-windows "--x-manifest-root=$PWD" "--x-install-root=$PWD\vcpkg_installed"
```

Restore NuGet packages (Windows App SDK, C++/WinRT, WIL, build tools):

```powershell
nuget restore urPDF/packages.config -PackagesDirectory packages -NonInteractive
```

### 2. Build the application

Once `vcpkg_installed\` is populated, pass `/p:VcpkgManifestInstall=false` so MSBuild skips re-running `vcpkg install` on every build.

**Unpackaged (MSI) build:**

```powershell
msbuild urPDF/urPDF.vcxproj /m /nologo /verbosity:minimal `
    /p:Configuration=Debug /p:Platform=x64 `
    /p:VcpkgTriplet=x64-windows /p:VcpkgManifestInstall=false `
    /p:AppxPackage=false /p:WindowsPackageType=None /p:GenerateAppxPackageOnBuild=false
```

Output executable: `out\msi\x64\Debug\bin\urPDF.exe` (or `Release` when `/p:Configuration=Release`).

For the [renderer benchmark](../tests/README.md#optional-renderer-benchmark-interactive-windows-desktop), use the unpackaged command above with `/p:Configuration=Release` and add `/p:RenderBenchmark=true`. Keep `/p:AppxPackage=false /p:WindowsPackageType=None /p:GenerateAppxPackageOnBuild=false`. MSBuild rejects packaged benchmark builds.

**Packaged (Store / MSIX) build:**

```powershell
msbuild urPDF/urPDF.vcxproj /m /nologo /verbosity:minimal `
    /p:Configuration=Release /p:Platform=x64 `
    /p:VcpkgTriplet=x64-windows /p:VcpkgManifestInstall=false `
    /p:AppxPackageSigningEnabled=false
```

Output executable: `out\store\x64\Release\bin\urPDF.exe`.

## Running tests

Build and run both native test suites:

```powershell
msbuild tests/urPDF.Tests.proj /m /nologo /verbosity:minimal `
    /p:Configuration=Debug /p:Platform=x64 `
    /p:VcpkgTriplet=x64-windows /p:VcpkgManifestInstall=false

vstest.console out\unit-tests\x64\Debug\urPDF.UnitTests.dll out\runtime-tests\x64\Debug\urPDF.RuntimeTests.dll /Platform:x64
```

See [`tests/README.md`](../tests/README.md) for full details on unit tests, runtime tests, settings integration tests, and interactive UI smoke tests.

## Directory layout for outputs

All build artifacts are written under the git-ignored `out\` directory:

- `out\store\<Platform>\<Configuration>\` — Store/MSIX binaries, intermediate files, and packages.
- `out\msi\<Platform>\<Configuration>\` — unpackaged binaries and staged MSI payload (`payload\`).
- `out\msi-benchmark\<Platform>\<Configuration>\` — isolated renderer benchmark binaries and intermediate files.
- `out\unit-tests\<Platform>\<Configuration>\` — `urPDF.UnitTests.dll`.
- `out\runtime-tests\<Platform>\<Configuration>\` — `urPDF.RuntimeTests.dll`.
- `out\installer\` — WiX MSI output (`bin\Release\urPDF.msi`).
