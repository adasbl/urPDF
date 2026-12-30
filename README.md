<div align="center">
  <img src="urPDF/Assets/logo.png" alt="urPDF logo" width="84" />

  <h1>urPDF</h1>

  <h3>Minimalist, high-performance native PDF reader for Windows 11 built on the MuPDF engine.</h3>

  <p>
    <a href="https://apps.microsoft.com/detail/9P181WBHDLN3">
      <picture>
        <source media="(prefers-color-scheme: dark)" srcset="docs/assets/microsoft-store-en-light.svg" />
        <source media="(prefers-color-scheme: light)" srcset="docs/assets/microsoft-store-en-dark.svg" />
        <img src="docs/assets/microsoft-store-en-dark.svg" alt="Download urPDF from the Microsoft Store" width="200" />
      </picture>
    </a>
  </p>

  <p>
    <small>or download the standalone MSI installer on <a href="https://github.com/adasbl/urPDF/releases">GitHub Releases</a></small>
  </p>
</div>

---

<br />

> [!NOTE]
> urPDF is under active development. Some features may still be experimental.

## Running urPDF

- **OS:** Windows 10 version 1809 (build 17763) or later (Windows 11 recommended).
- **Microsoft Store (recommended):** Install urPDF from the [Microsoft Store](https://apps.microsoft.com/detail/9P181WBHDLN3) for automatic updates.
- **MSI installer:** Prebuilt per-user MSI installers on [GitHub Releases](https://github.com/adasbl/urPDF/releases) target `x64` (no administrator rights required).

## Building from Source

Source configurations exist for `x64`, `ARM64`, and `Win32`, with `x64` recommended.

Building requires Visual Studio 2026 (toolset `v145`), Windows SDK `10.0.26100.0`, C++20, NuGet package restore, and `vcpkg` (MuPDF is managed via [`vcpkg.json`](vcpkg.json)).

- **Build guide:** [`docs/building.md`](docs/building.md) (Store/MSIX and unpackaged MSI variants)
- **Testing:** [`tests/README.md`](tests/README.md) (unit, runtime, integration, and smoke tests)
- **Releasing:** [`docs/releasing.md`](docs/releasing.md) (versioning, MSI/Store packaging, and release automation)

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

urPDF processes all documents locally on your device and works offline.
Network requests are limited to update checks via Microsoft Store or GitHub Releases.

See [PRIVACY.md](PRIVACY.md) for details.

## Security
To report a security vulnerability, please follow the instructions in [SECURITY.md](SECURITY.md).
