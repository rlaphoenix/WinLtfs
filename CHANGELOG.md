# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- `-o ro` to mount read-only, and `-d` to log the file system requests from Windows.
- The install folder is added to `PATH`, so the tools run from any terminal.
- Event Log entries now show their message: the `WinLtfs` event source is registered at install.

### Changed

- `ltfs.exe` uses WinFsp's native file system API instead of its FUSE layer. Files, folders,
  symbolic links, extended attributes and the attribute DeviceIoControl codes work as before.
- Index backups are on by default and go to `%ProgramData%\WinLtfs\Indexes` at every mount and
  unmount (they were off unless `-o capture_index` was given, and went to `C:\tmp\ltfs`).
  `-o nocapture_index` turns them off. The default work directory is `%ProgramData%\WinLtfs`.
- Built with the Microsoft C compiler and CMake. The programs need only Windows and WinFsp: the
  engine, tape backends, I/O schedulers and key managers are one `winltfs.dll`, replacing
  `libltfs.dll`, the plugin and message-catalog DLLs, `winfsp-x64.dll` and the MinGW runtime.
  XML and Unicode handling use Windows' own XmlLite and NLS. The installed size is about 1 MB.
- The setup program installs WinFsp only when it is missing or older than 2.2, instead of offering
  it as an optional task, and removes the DLLs that earlier versions installed.
- Identify as WinLtfs instead of HPE StoreOpen 3.5.0 in tape labels, indexes, the cartridge memory
  (Application Vendor/Version), the `ltfs.software*` attributes, and startup logs.
- The configuration file is optional, and moved from `C:\ProgramData\HPE\LTFS\ltfs.conf` to
  `C:\ProgramData\WinLtfs\ltfs.conf`, so an installed HPE StoreOpen config is never picked up by
  accident. Its `plugin` lines are ignored, as the backends are built in.
- FUSE-only mount options (`uid`, `gid`, `umask`, `fmask`, `dmask`, `allow_other`) are ignored with
  a warning.
- Thread IDs in log messages are now the Windows thread IDs shown by debuggers and Process Explorer.

### Fixed

- Opening or formatting a tape failed with `Backend SCSI subsystem error from DeviceIOControl (0x57)` and
  `Cannot get maximum device blocksize` on host adapters that require aligned SCSI data buffers (common
  for SAS HBAs and the Microsoft iSCSI Initiator). Data buffers are now aligned to the adapter's requirement.
- `ltfsck` could crash listing rollback points or volume details when an index timestamp fell outside
  1970-3000; such times are now shown in UTC.
- Creating a symbolic link whose target is longer than about 4,000 characters could crash.
- Files written through the mount stayed marked as open for write in the index.
- Ctrl+C now stops `mkltfs` and `ltfsck` at a safe point instead of ending them mid-operation.
- `mkltfs --wipe` rejected tape backend `-o` options, and `-p` did not show key manager options.
- A failed label write while formatting, or a failed write of the last block of an index, could
  be reported as success.
- An error preparing the index-partition placement rules made every file match them.

### Security

- Bundle WinFsp 2026 (2.2.26323) instead of WinFsp 2025 (2.1.25156), fixing driver vulnerabilities
  CVE-2026-3006 and CVE-2026-7162 among others. The bundled installer now also passes Smart App Control,
  and mounting on a directory path ending in a backslash no longer crashes.

## [1.2.0] - 2026-09-25

### Added

- Read-only tape attributes (MAM) exposed through WinFsp, with MAM discovery and paged attribute queries.
- Inno Setup installer bundling WinFsp.
- WinLtfs version in the `ltfs`, `mkltfs`, `unltfs` and `ltfsck` startup logs.

### Fixed

- Target Windows 7 SP1 / Server 2008 R2 SP1.
- Block creation of the `$RECYCLE.BIN` folder on the mounted tape.
- Clear stale sense data before every SCSI command.
- `strcasestr` is now case-insensitive.

## [1.1.1] - 2026-09-25

### Fixed

- Ignore mount manager prefixes when getting the drive letter.

## [1.1.0] - 2026-09-20

### Added

- Drive label and icon for mounted tapes.
- LTO tape drive support matrix in the README.

### Fixed

- Link plugins with relative paths so the distribution works wherever it is extracted.

## [1.0.0] - 2026-09-16

Initial release.

[Unreleased]: https://github.com/rlaphoenix/WinLtfs/compare/v1.2.0...HEAD
[1.2.0]: https://github.com/rlaphoenix/WinLtfs/compare/v1.1.1...v1.2.0
[1.1.1]: https://github.com/rlaphoenix/WinLtfs/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/rlaphoenix/WinLtfs/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/rlaphoenix/WinLtfs/releases/tag/v1.0.0
