# Dreamcast CD/GD-ROM examples and diagnostics

These programs are executable documentation, but they do not all have the same
risk or media requirements.

## General API demonstrations

Read the [migration guide](../../../doc/disc-backend-defaults.md) before switching a BIOS application. The [DMA rules](../../../doc/direct-gdrom-dma-invariants.md) cover alignment, supported destinations and when buffers can be reused.

- `g1-command-ownership` and `bios-read-contract` check firmware command serialization and read error handling.
- `backend-defaults` checks direct defaults and explicit BIOS selection without
  reading a disc; its staged-session dispatch endpoints are link-time spies.
- `read-routing` checks generic direct format/read/reinitialization routing,
  independent BIOS state, and failure preservation with transport spies.
- `convenience-routing` checks direct-default metadata, subcode, and playback
  controls, explicit BIOS alternatives, and error mapping with transport spies.
- `request` demonstrates request status, cancellation, callback dispatch, and
  the required wait/callback-wait/destroy lifetime sequence.
- `sector-range` demonstrates bounded FAD ranges over BIOS and direct backends.
- `media-recognition` demonstrates BootROM recognition and disc identity.
- `stream` demonstrates direct staged DMA with two transfers and a direct PIO
  reference comparison. `stream-bios` deliberately selects the legacy BIOS
  PIO/DMA streaming interface; it is not the default streaming template.
- `cdda-status` demonstrates typed synchronous/asynchronous CDDA status and an
  optional media-swap exercise. It requires audio track 2.

## Direct-transport validation

The `direct-*` programs validate the post-boot SPI transport, now the default
for `/cd` and the range/staged-session constructors. Most need
a purpose-built data or mixed-mode image. They are integration tests rather
than minimal application templates; read each directory's README before use.

- `direct-aica` publishes an allocated wave-RAM offset after a complete load.
- `direct-gaps-stage` uses leased bridge SRAM, then transfers to RAM through G2. A missing or busy bridge skips the test.
- `direct-status` and `direct-geometry` are read-only diagnostics.
- `direct-raw-pio` and `direct-raw-dma` use the production driver with simulated
  register access to check raw-sector contracts. They need no disc and provide
  software regression coverage, not live transport or physical-drive proof.
- `direct-dma-chain` exercises the real request queue and large-read planner
  with simulated physical transfers, including fairness, cancellation, and cleanup.
- `direct-read`, `direct-async`, and `direct-iso9660` compare direct data with
  the BIOS-backed path and verify DMA guards/progress.
- `direct-cdda` actively controls audio playback.
- `direct-lifecycle` sends `SET_MODE` and performs an SPI soft reset.
- `direct-recovery` deliberately aborts DMA and excludes its destination from
  the Holly protection window. Run it alone on a disposable emulator instance
  before considering physical-hardware validation.

All asynchronous examples must leave a request in a terminal state, wait for
its application callback, and only then destroy it. A failed wait first requests
cancellation and performs the same bounded drain sequence. Do not copy only the
success half of an example into application code.
