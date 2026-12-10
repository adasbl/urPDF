<div align="center">
  <img src="urPDF/Assets/logo.png" alt="urPDF logo" width="84" />

  <h1>urPDF</h1>

  <p>Minimalist, high-performance native PDF reader for Windows 11 built on the MuPDF engine.</p>

  <p>
    <a href="https://github.com/adasbl/urPDF/releases"><strong>Download</strong></a>
  </p>
</div>

<br />

> [!NOTE]
> urPDF is under active development. Some features, including printing, may still be experimental.

## Requirements

### Running urPDF
- Windows 10 version 1809 (build 17763) or later (Windows 11 recommended).
- Prebuilt per-user MSI installers on [GitHub Releases](https://github.com/adasbl/urPDF/releases) target `x64` (no administrator rights required).

### Building from Source
Source configurations exist for `x64`, `ARM64`, and `Win32`, with `x64` recommended.

Building requires Visual Studio 2026 (toolset `v145`), Windows SDK `10.0.26100.0`, C++20, NuGet package restore, and `vcpkg` (MuPDF is managed via [`vcpkg.json`](vcpkg.json)).

- See [`docs/building.md`](docs/building.md) for setup and build instructions (Store/MSIX and unpackaged MSI variants).
- See [`tests/README.md`](tests/README.md) for running unit, runtime, integration, and smoke tests.
- See [`docs/releasing.md`](docs/releasing.md) for versioning, MSI/Store packaging, and release automation.

## Dependencies
- **MuPDF** — PDF parsing and rendering engine. See the [MuPDF documentation](https://mupdf.readthedocs.io/).
- **WinUI 3 / Windows App SDK** — native Windows user interface.
- **C++/WinRT** — language projection for Windows Runtime APIs.
- **WIL (Windows Implementation Libraries)** — RAII helpers and Windows API utilities.
- **WiX Toolset** — MSI installer packaging ([`installer/urPDF.wixproj`](installer/urPDF.wixproj)).

## License
The urPDF source code is distributed under the [GNU Affero General Public License v3.0](LICENSE).

MuPDF is a separate third-party dependency with its own licensing terms. See the [MuPDF licensing information](https://mupdf.com/licensing/) before redistributing urPDF or distributing a modified build.

## Privacy
urPDF is designed to work offline. It does not collect, store, transmit, or share personal data, telemetry, or user documents. All document processing takes place locally on the device.

See [PRIVACY.md](PRIVACY.md) for the project's privacy statement.

## Security
To report a security vulnerability, please follow the instructions in [SECURITY.md](SECURITY.md).
