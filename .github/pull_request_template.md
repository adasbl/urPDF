<!-- Title convention: `Feat/<issue>: <short lowercase summary>` (or `Fix/`, `Perf/`, `Refactor/`, `Docs/`, `Chore/`, `CI/`; omit `/<issue>` if there is no issue). -->
<!-- For multi-PR tracking rollups, use `?template=tracking.md` (or `gh pr create --template tracking.md`). -->

## Changes

<!-- Summarize the behavior or outcome in 2–5 short imperative bullets (e.g., "Add...", "Fix...").
Lead with a brief context sentence if there is no linked issue.
Use a neutral, impersonal tone and describe the resulting behavior or state.
Make the affected feature, component, or document the subject of the sentence.
Avoid meta-references such as "This PR", "This update", or "This change".
Keep it high-level: avoid file paths, class/method names, and low-level details unless the PR is purely CI or refactoring.
Use **bold** for UI labels/settings and `code` for tests, commands, or config keys.
For UI changes, include before/after screenshots or a short recording if helpful. -->

-

## Verification

<!-- One short sentence per bullet; omit detailed checklists, extra parenthetical notes, and generic CI bullets (GitHub Checks already show CI status).
Use `code` for build configs, test suites, and scripts. Include local-only scripts (`WindowSettings.Integration.ps1`, `ActivationSmoke.ps1`, `DragSmoke.ps1`) or Store/MSIX/WACK verification when relevant.
Note caveats (failed optional checks, skipped cases, known warnings) in the same bullet as `<Tool>: <result>; <brief caveat>` rather than splitting across bullets.
Put lengthy verification matrices, detailed tool reports, or benchmark tables in a `<details>` block. Example:
- Unpackaged `Debug|x64` build succeeded.
- `urPDF.UnitTests`: X/X passed (`Debug|x64`).
- `urPDF.RuntimeTests`: X/X passed (`Debug|x64`).
- `ActivationSmoke.ps1`: X/X passed.
- Windows App Certification Kit: passed overall; optional checks X and Y failed.
- Manual UI verification passed. -->

-

---

<!-- Use "Closes #..." if this PR resolves an issue, "Refs #..." if partial, or remove this section if none. -->
Closes #
