# Open-source software policy

## Rule

IssueTrace Desk, Relay and CLI use the project's `GPL-3.0-or-later` license for
first-party code. This policy applies to runtime dependencies, build and release
tools, and update components. Use OSI-approved licenses, or reviewed
public-domain components such as SQLite. Check GPL compatibility for combinations
that are linked, bundled or otherwise distributed together. Platform exceptions
are listed below.

Keep the default build and deployment self-contained or self-hostable using
open-source components. Commercial-only modules, proprietary SDK libraries,
telemetry SDKs and mandatory proprietary hosted services are outside this
policy.

## Relay, CLI and AI integrations

- **Relay** must support a fully self-hosted deployment, including an open-source
  path for identity, database and any infrastructure required by its release.
  Deployments can use a standard OIDC endpoint. A proprietary identity provider
  may only be an optional administrator choice, outside the open-source baseline.
- **CLI** local commands work without an account, external service or AI model.
  Relay commands use the same documented API as other clients. Avoid
  vendor-specific SDKs that would tie either command group to a provider.
- **AI** is optional for both Desk and Relay. Manual workflows and rule-based
  routing and follow-ups work without an AI endpoint. Existing team assistants
  may use the documented API as external clients. Closed models and hosted AI
  services are not bundled, fetched by default or required for any baseline
  workflow. Strict open-source deployments leave proprietary integrations disabled.
- **Bundled or recommended open-source AI profiles** require separate review of
  the inference runtime, model parameters, training code and data information.
  Downloadable weights alone do not qualify as open-source AI. Record the model
  version and its redistribution terms before bundling or automatically
  downloading it. See the [Open Source AI Definition][osaid].

Drogon and Vue are design candidates for Relay. Approve the exact versions,
plugins, transitive dependencies and container base image before adding them to a
release dependency lock.

## Platform exception

Building installable software for macOS requires Apple's SDK, code-signing and
notarization tools. Running and signing for Windows may require operating-system
SDK facilities. These target-platform requirements are permitted exceptions;
they must not become runtime product dependencies beyond what the operating
system already provides.

Windows builds use MinGW-w64 rather than MSVC. Windows Authenticode signing uses
an open-source signing client where compatible with the selected executable
format; certificates and the operating-system trust service are external release
credentials, not linked software dependencies.

## Approved baseline

| Component | Purpose | License |
|---|---|---|
| IssueTrace | Application | GPL-3.0-or-later |
| Qt Community | UI and OS integration | LGPL-3.0/GPL-3.0 |
| CMake | Build system | BSD-3-Clause |
| Ninja | Build executor | Apache-2.0 |
| GCC/MinGW-w64/LLVM | Compilers | GPL-compatible/Apache-2.0 |
| SQLite | Local workspace and FTS5 search | Public domain |
| libxlsxwriter | XLSX export | BSD-2-Clause |
| System tar (libarchive/bsdtar or GNU tar) | Offline archive listing and extraction | BSD-2-Clause/GPL-3.0-or-later |
| cpp-httplib | Relay HTTP server, 0.68.0 | MIT |
| nlohmann/json | Relay JSON, 3.12.0 | MIT |
| OpenSSL 3 | Relay token hashing on Linux, supplied by the OS | Apache-2.0 |

Relay uses Windows CNG and macOS CommonCrypto for token hashing on their target
systems, under the platform exception above.

IssueTrace's direct Qt dependencies are Qt Core, Gui, Qml, Quick, Quick Controls
2 and Widgets. Widgets is used only for the system tray menu; all visible main
UI remains QML. Native deployment may copy additional open-source transitive Qt
modules selected by the platform style. Such runtime modules are permitted only
when recorded by the release dependency evidence. Qt Test and Qt Quick Test are
build-only dependencies and must be removed from end-user archives.

The dependencies listed above are release dependencies and are recorded in
the platform dependency locks and generated CycloneDX SBOM.

Record the actual license selected for each distributed Qt module. For modules
distributed under the LGPL, verify the applicable notices, corresponding-source
provision and user replacement or relinking requirements against the final
artifact. See [Qt's license obligations][qt-obligations].

GPL-only Qt add-on modules and Qt Marketplace components require an explicit ADR
before use. Qt WebEngine is prohibited because IssueTrace does not need a browser
runtime and its dependency/license surface is disproportionate.

## Dependency admission

Before adding or updating a dependency:

1. Record its exact version, upstream URL and SPDX license identifier.
2. Review direct and transitive licenses for GPL compatibility.
3. Pin a release tag or archive checksum; never depend on an unpinned branch.
4. Build it from public source or use a reproducible public binary with checksum.
5. Record its applicable notices and source availability in
   `THIRD_PARTY_NOTICES.md`. Include required license texts and meet the source
   and redistribution terms of the chosen license in the release.
6. Confirm that the dependency is available on all affected target platforms.

No dependency is approved merely because its repository is publicly visible.
The license must explicitly grant open-source rights.

## Release evidence

Every release must publish or bundle:

- corresponding source for the exact binary release, including the relevant
  build scripts and patches, and the corresponding source for redistributed
  dependencies where their licenses require it;
- `LICENSE` and `THIRD_PARTY_NOTICES.md`;
- an SPDX or CycloneDX software bill of materials;
- dependency versions and source archive checksums;
- checksums for every user-facing portable artifact and update package.

Apply the same checks separately to Desk packages, CLI archives and any Relay
archive or container image. Inspect the final payload, including frontend
assets, packaged fonts, native libraries and container base layers. Verify that
each released component's baseline workflow works with proprietary endpoints
disabled.

[osaid]: https://opensource.org/ai/open-source-ai-definition
[qt-obligations]: https://www.qt.io/development/open-source-lgpl-obligations
