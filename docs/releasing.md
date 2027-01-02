# Packaging and Releasing urPDF

This guide documents version management, building the per-user MSI installer and Microsoft Store upload package locally, and triggering automated GitHub Releases.

For general build prerequisites and dependency restore steps, see [building.md](building.md).

## Versioning

urPDF uses a single `X.Y.Z` version across the repository. The canonical list of files carrying the version is defined in [`scripts/version-sources.ps1`](../scripts/version-sources.ps1):

- [`vcpkg.json`](../vcpkg.json) (`version-string`) — also read at build time by [`urPDF/urPDF.vcxproj`](../urPDF/urPDF.vcxproj) (for `urPDF.version.rc` `VERSIONINFO`) and by [`installer/urPDF.wixproj`](../installer/urPDF.wixproj) (for MSI `ProductVersion`).
- [`urPDF/Package.appxmanifest`](../urPDF/Package.appxmanifest) (`X.Y.Z.0`, four-part MSIX format).

About and Updates display the version compiled from `vcpkg.json`. The release workflow marks all `0.x` versions as betas. MSI installations on that channel check for both beta and stable releases. Stable installations check only for stable releases.

### Bumping the version

Use [`scripts/bump-version.ps1`](../scripts/bump-version.ps1) instead of editing version fields by hand:

```powershell
# Preview changes without modifying files
.\scripts\bump-version.ps1 -Version 0.5.0 -WhatIf

# Update all version sources
.\scripts\bump-version.ps1 0.5.0
```

### Verifying version consistency

CI runs [`scripts/check-version.ps1`](../scripts/check-version.ps1) on every build to ensure all files match `vcpkg.json`:

```powershell
# Check source files
.\scripts\check-version.ps1

# Also check against a release tag and/or built executables
.\scripts\check-version.ps1 -Tag v0.5.0 -ExePath out/store/x64/Release/bin/urPDF.exe, out/msi/x64/Release/bin/urPDF.exe
```

## Building the per-user MSI installer locally

The MSI installer is defined in [`installer/Package.wxs`](../installer/Package.wxs) and [`installer/urPDF.wixproj`](../installer/urPDF.wixproj) using **WiX Toolset 7**. It installs per-user (`Scope="perUser"`, no administrator rights required) into `%LOCALAPPDATA%\Programs\urPDF`, creates a Start Menu shortcut, and registers `.pdf` support under `HKCU` (for *Open with* and *Default apps*) without taking over the user's default PDF viewer.

> [!IMPORTANT]
> Never change `UpgradeCode` in [`installer/Package.wxs`](../installer/Package.wxs), or upgrades will install side-by-side instead of replacing the previous version.

### 1. Build the unpackaged Release binary

The MSI requires a `Release` unpackaged build (the debug C++ runtime is not redistributable):

```powershell
msbuild urPDF/urPDF.vcxproj /m /nologo /verbosity:minimal `
    /p:Configuration=Release /p:Platform=x64 `
    /p:VcpkgTriplet=x64-windows /p:VcpkgManifestInstall=false `
    /p:AppxPackage=false /p:WindowsPackageType=None /p:GenerateAppxPackageOnBuild=false
```

### 2. Stage and verify the self-contained payload

Run [`scripts/stage-msi-payload.ps1`](../scripts/stage-msi-payload.ps1):

```powershell
.\scripts\stage-msi-payload.ps1 -Configuration Release -Platform x64
```

This script:
1. Copies `out\msi\x64\Release\bin\` to `out\msi\x64\Release\payload\` (excluding `.pdb`, `.lib`, `.exp`, etc.).
2. Bundles the app-local `Microsoft.VC145.CRT` DLLs from Visual Studio 2026.
3. Checks the staged DLLs and the embedded `urPDF.exe` manifest (via `mt.exe`) for excluded SDK components. Runs `dumpbin /dependents` on every `.exe` and `.dll` to verify that all static dependencies exist in the payload or in Windows itself and that no debug runtimes are referenced.
4. Starts `urPDF.exe` with a minimal `PATH` (`System32` and `Windows` only) and checks that all loaded non-Windows modules come from the payload. Pass `-SkipSmokeTest` to skip step 4 if needed.

The self-contained build excludes the unused Windows App SDK AI, ML and Widgets components before the SDK collects files and generates the activation manifest. This also removes ONNX Runtime, DirectML and Workloads. The project keeps the NuGet imports for SDK dependency checks and disables ML auto-initialization only for self-contained builds.

After an SDK update, start with a clean build output directory. If staging reports an excluded library, check for stale files and review the SDK component list and manifest generation together. Deleting DLLs during staging can leave registrations pointing to missing files.

### 3. Build the MSI package

WiX 7 requires accepting the OSMF EULA (see <https://wixtoolset.org/osmf/>):

```powershell
dotnet build installer/urPDF.wixproj -c Release -nologo -v:minimal -p:AcceptEula=wix7
```

- Output: `out\installer\bin\Release\urPDF.msi`.
- Default CAB compression is `high`; pass `-p:CompressionLevel=none` for faster local iteration.

> [!NOTE]
> To verify PDF rendering, install the MSI on a clean Windows x64 machine without Visual Studio, Microsoft Store or a preinstalled Windows App Runtime. Open a multipage PDF and check that pages render when you navigate and zoom.

## Building the Microsoft Store package (`.msixupload`)

```powershell
msbuild urPDF/urPDF.vcxproj /m /nologo /verbosity:minimal `
    /p:Configuration=Release /p:Platform=x64 `
    /p:VcpkgTriplet=x64-windows /p:VcpkgManifestInstall=false `
    /p:AppxPackageSigningEnabled=false `
    /p:GenerateAppxPackageOnBuild=true `
    /p:UapAppxPackageBuildMode=StoreUpload `
    /p:AppxBundle=Never
```

Output: `out\store\x64\Release\packages\*.msixupload` (unsigned; Partner Center signs it after submission).

> [!NOTE]
> Before submitting to Partner Center, ensure the `Identity` (`Name` and `Publisher`) in [`urPDF/Package.appxmanifest`](../urPDF/Package.appxmanifest) matches the reserved Store identity.

## Automated GitHub Releases

The [`.github/workflows/build.yml`](../.github/workflows/build.yml) workflow handles CI builds, test execution, and GitHub Releases on `windows-2025-vs2026`.

### Repository prerequisites

- Repository variable **`WIX_EULA_ID`** must be set to `wix7` (after reviewing the WiX OSMF EULA).

### Publishing a release

A push to `main` whose top commit subject matches **`bump: version X.Y.Z`** triggers a full release build and publishes a GitHub Release automatically:

1. Ensure `main` is green and ready to release.
2. Run `.\scripts\bump-version.ps1 X.Y.Z` and review the diff.
3. Commit with the exact subject `bump: version X.Y.Z` and push to `main`.
4. The `build` job runs full-optimization (`WholeProgramOptimization=true`) Store and unpackaged `Release | x64` builds, verifies version consistency and embedded executable versions, stages and checks the MSI payload, runs `urPDF.UnitTests` and `urPDF.RuntimeTests`, builds the compressed MSI, and uploads `msi-installer` and `msix-store-upload` artifacts.
5. Once `build` succeeds, the `release` job creates tag `vX.Y.Z` on the tested commit and publishes a GitHub Release attaching `urPDF-X.Y.Z-x64.msi` along with its SHA-256 checksum.
   - Versions matching `0.*` are automatically marked as prereleases (`--prerelease`).
   - Because the MSI is not code-signed, the release notes include a Windows SmartScreen warning.

### Manual artifact builds

Running the workflow manually via **Actions > Build and test > Run workflow** (`workflow_dispatch`) produces full-release `msi-installer` and `msix-store-upload` workflow artifacts without creating a git tag or publishing a GitHub Release.

## Microsoft Store updates

The [Microsoft Store workflow](../.github/workflows/microsoft-store.yml) uses the GitHub environment `microsoft-store`. Restrict it to the `main` branch, require a reviewer, and disable administrator bypass. A solo maintainer needs self-review enabled. Keep the Partner Center application's secret in the environment secret `MSSTORE_CLIENT_SECRET`. Set environment variables `MSSTORE_TENANT_ID`, `MSSTORE_CLIENT_ID`, `MSSTORE_SELLER_ID` and `MSSTORE_PRODUCT_ID`. Follow [Microsoft's setup guide](https://learn.microsoft.com/en-us/windows/apps/publish/msstore-dev-cli/github-actions?tabs=msix) for the Entra application and publish the first version in Partner Center.

### Verify access

Select **Actions > Microsoft Store > Run workflow** on `main`, then **Review deployments** and approve the environment. This always runs `verify`. It reads the product, checks the package identity and checks for a published version and any pending submission. It cannot confirm write permission. It does not build, upload or create a draft. Repeat after rotating credentials.

### Publish a stable release

For a stable release commit, **Build and test** automatically calls `publish` after the build succeeds, independently of the GitHub Release job. PRs, 0.x releases and manual builds never submit updates. Check the commit and version before approving the Store deployment. The job repeats verification and submits the same `msix-store-upload` artifact for certification. Track certification and availability in Partner Center.

The single x64 upload replaces the entire package set in the new submission. Revisit `--replacePackages` before supporting additional architectures. Avoid concurrent edits in Partner Center because the CLI can delete a draft created after the preflight check. Manual verification reports pending submissions without failing. If the publication preflight finds a pending submission or publication fails, check Partner Center before retrying. Resolve any draft or wait for certification. Only rerun the Store job if the version was not already submitted and the original artifact is still available (14 days).
