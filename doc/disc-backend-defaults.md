# Migrating to direct disc access

Generic disc calls and the ISO9660 filesystem now use the direct drive backend for CD and CD-R media. Applications that depend on the firmware command server can opt in explicitly. Select the filesystem backend before opening anything under `/cd`.

```c
#include <dc/fs_iso9660.h>

int use_bios_for_cd(void) {
    return fs_iso9660_set_backend(FS_ISO9660_BACKEND_BIOS);
}
```

For a standalone read, use `cdrom_bios_read_sectors_ex` to select firmware independently of the filesystem. See the [examples](../examples/dreamcast/cdrom/README.md) and [DMA lifetime rules](direct-gdrom-dma-invariants.md).

## Choosing a backend

| Entry point | Default | Explicit BIOS selection |
| --- | --- | --- |
| `/cd` reads, metadata, async reads, staged sessions, preseek | Direct SPI/Holly | `fs_iso9660_set_backend(FS_ISO9660_BACKEND_BIOS)` before the first mount attempt |
| Cached media sampling | Direct SPI | Follows the `/cd` selection |
| `cdrom_sector_range_open` | Direct, 2048-byte Mode-1 sectors | `cdrom_bios_sector_range_open` |
| `cdrom_stream_session_start` | Direct, 2048-byte Mode-1 sectors | `cdrom_bios_stream_session_start` |
| `cdrom_seek_async` | Direct SPI seek | `cdrom_bios_seek_async` |
| `cdrom_cdda_get_status`, `cdrom_cdda_get_status_async` | Direct SPI Q-channel query | `cdrom_bios_cdda_get_status`, `cdrom_bios_cdda_get_status_async` |
| `cdrom_get_status`, `cdrom_read_toc` | Direct SPI status/TOC query | `cdrom_bios_get_status`, `cdrom_bios_read_toc` |
| `cdrom_read_sectors`, `cdrom_read_sectors_ex`, `cdrom_read_sectors_async` | Direct PIO/DMA with captured generic format | Corresponding `cdrom_bios_read_sectors*` APIs |
| `cdrom_change_datatype` | Generic direct-read format selection | `cdrom_bios_change_datatype` |
| `cdrom_reinit`, `cdrom_reinit_ex`, `cdrom_set_sector_size` | Direct post-boot reset/probe and format selection | Corresponding `cdrom_bios_*` APIs |
| `cdrom_get_subcode` | Direct SPI subcode query | `cdrom_bios_get_subcode` |
| `cdrom_cdda_play`, `cdrom_cdda_pause`, `cdrom_cdda_resume`, `cdrom_spin_down` | Direct SPI playback/drive control | Corresponding `cdrom_bios_*` APIs |
| Staged streaming | `cdrom_stream_session_start` and request/session lifecycle | `cdrom_bios_stream_session_start`, or legacy `cdrom_bios_stream_*` |

The raw constructors do not inherit the filesystem's selection or the BIOS
sector-size setting. Use the format-selecting `gdrom_direct_*` constructors
for Mode-2 Form-1. Direct staged sessions require nonzero startup and idle
timeouts and a sector count from 1 to 65535. The named BIOS constructor retains
the previous sector-size and zero-startup-timeout behavior.

There is no automatic fallback to the BIOS server after a direct failure.
Backend selection for `/cd` locks on the first mount attempt.
Shutting down and reinitializing the filesystem restores the direct default.
Zero selects BIOS explicitly.

Seek and typed CDDA queries likewise do not inherit `/cd` selection. Direct
async calls require a nonzero timeout; the explicit BIOS calls retain zero
for no timeout. The synchronous typed query uses a 10000 ms primary-command
timeout (bounded recovery may take additional time) and preserves the common
`ERR_*` return vocabulary, including atomically captured drive sense. Use
`gdrom_direct_cdda_get_status` when a custom timeout or raw trace is needed.
The BIOS-only internal seek helpers used by explicitly selected BIOS ranges
and filesystem descriptors are unchanged.

Drive status and TOC also use a 10000 ms primary-command timeout and remain
independent of `/cd` selection. Status preserves its actual legacy `0`/`-1`
return convention (not the `ERR_*` enum), permits either output to be NULL,
and sets supplied outputs to -1 on failure, even if the direct diagnostic
transport decoded a payload before CHECK. It requires thread context; the
bounded G1 command path rejects interrupt-context calls with `EPERM`.
TOC retains `ERR_*` results and both density-area choices. The explicit BIOS
filesystem mount and BIOS-reference/reuse examples call the named BIOS
versions, so their selected transport is not changed by these defaults.

Both `/cd` backends and all media-reading examples request the low-density
TOC unconditionally, matching upstream KOS even when status reports `CD_GDROM`.
Direct track-number CDDA playback also stays in the low-density TOC and fails
with `ENOENT` when the requested tracks are absent, without a high-density
retry. The explicit TOC-query area argument is retained for API compatibility;
metadata queries are not a promise of high-density GD-ROM data-read support.
Raw caller-supplied FAD APIs retain their existing contracts: no arbitrary
numeric sector cutoff, per-read media probe, or new BIOS fallback is introduced.

Raw subcode and playback controls also use direct SPI, independently of `/cd`,
with 10000 ms primary-command timeouts plus bounded recovery and `ERR_*`
results. Subcode output is only valid on success. Play retains repeat-count
saturation at 15 (infinite), but now rejects invalid modes/ranges with
`ERR_SYS`/`EINVAL`. The named BIOS play call retains the legacy invalid-mode
successful no-op and unbounded wait. Explicit BIOS typed CDDA status uses the
named BIOS subcode query; it does not cross into the direct driver.

## Sector formats and compatibility boundaries

The BIOS side of sector reads and format selection now has explicit names:
`cdrom_bios_read_sectors`, `cdrom_bios_read_sectors_ex`,
`cdrom_bios_read_sectors_async`, `cdrom_bios_change_datatype`,
`cdrom_bios_reinit`, `cdrom_bios_reinit_ex`, and `cdrom_bios_set_sector_size`.
Their generic counterparts now use direct transport. Boot setup, BIOS
filesystem/range paths, and BIOS read-reference examples use explicit functions
and retain their selected backend.

Generic format state is independent of the BIOS mode and explicit direct API
arguments. Supported cooked layouts are DATA_AREA/2048 with track type 1024
(Mode-1) or 2048 (Mode-2 Form-1); full raw is WHOLE_SECTOR/2352 with track type
0. DEFAULT part selects the corresponding layout, and size -1 means 2048.
Cooked track type -1 performs a direct readiness probe only during selection,
choosing Mode-2 Form-1 for CD_CDROM_XA and Mode-1 otherwise, preserving the
legacy selection rule. Raw track type -1 means any type without a probe.
Unsupported combinations fail with ERR_SYS/ENOTSUP before probing/resetting.
Failed selection preserves the old format. Successful boot-time BIOS setup
seeds the generic format once; before initialization it defaults to Mode-1.
After a media change, callers must select/reinitialize again.

Generic synchronous reads use one 10000 ms execution deadline. Generic async
reads capture the format at submission and require a nonzero timeout; unlike
the old BIOS alias, zero is now rejected with EINVAL. The explicit BIOS async
API retains zero-as-unlimited. Raw DMA requires even counts; deliberate PIO
selection supports odd counts. No read performs automatic format probing,
mode mutation, or transport fallback.

Generic reinitialization validates the format before the direct SPI reset and
uses the resulting readiness status for automatic selection, without a second
probe. A 10000 ms primary deadline plus bounded recovery applies. Media-state
errors are propagated even when reset transport succeeded. Format publication
occurs only on success, although failure may still have changed hardware state.
Callers must serialize reset/reinitialization against reads and streams on
both backends; G1 ownership does not make a multi-command read atomic.

BIOS sector-size bookkeeping now changes only after the firmware accepts a
mode update. Failed automatic track-type queries stop before submitting any
mode change. Callers must still serialize mode changes against outstanding
BIOS reads/streams, including requests waiting in the queue; command-level G1
ownership does not make global sector-mode changes safe for queued reads.

The direct path has an explicit per-call format contract for cooked/raw sectors.
Queued reads capture their format rather than depend on a later mode change.
The synchronous `gdrom_direct_read_sectors` PIO entry point now also accepts
`GDROM_DIRECT_SECTOR_RAW2352`: complete 2352-byte sectors without subchannel
data, into a two-byte-aligned destination. Large PIO reads are split into
commands of at most sixteen sectors, including odd raw tails, with one
absolute deadline and G1 release between commands. Format selection
is explicit per call, independent of the BIOS mode. Short transfers fail with
`EPROTO`; excess data is drained without overrunning the destination and fails
with `EMSGSIZE`. No commands after the failure are issued; earlier output
is retained and the transport record accumulates the transferred byte count.
Other diagnostic fields describe the last command attempted. Buffer-size,
pointer-wrap, and FAD-span validation precede all I/O. There is no allocation
or automatic backend switch.

`gdrom_direct_read_sectors_pio_async` now provides the same arbitrary-count
PIO read as an explicit queued choice, including odd RAW2352 counts and
two-byte-aligned buffers. Format and counts are copied at submission. Its
execution deadline excludes initial queue residence; cancellation follows
the polled transport's checks and bounded recovery. G1 releases between
commands, but PIO occupies the request worker for the whole operation rather
than requeueing like DMA chains. No payload staging or other transport is
used. Request progress counts copied bytes after each command attempt, while
the cumulative transport trace also includes excess bytes drained on error.
The result remains untouched on pre-execution cancellation or admission failure.

Direct DMA accepts RAW2352 for even counts, with a
32-byte-aligned destination and exact sectors * 2352 byte accounting. This
applies to synchronous/queued RAM or PVR destinations and leased GAPS SRAM.
The queued executor captures format and byte counts at submission and uses
that same size for the execution-time lease claim. GAPS operations remain
limited to sixteen sectors. Synchronous RAM/PVR reads split larger ranges into
bounded commands without allocating queue or staging state. The full range is
validated before I/O; one absolute deadline covers the read and G1 waits.
G1 is released between commands, so other disc operations may interleave.
The result's `transferred` field is cumulative (including partial failures),
while the remaining fields describe the last attempted command. No later
command is issued after failure. Normal queued RAM/PVR reads can
span multiple commands: each is limited to sixteen sectors and requeued at
the tail afterward. One chain deadline starts at first execution and includes
time spent waiting between segments. Initial queue residence is not charged.
The complete destination and FAD span are checked at admission. One small
metadata record is reclaimed before terminal publication; no payload staging
or per-segment allocation is used. Request status is cumulative; an optional
transport trace describes the last hardware command executed. Two raw sectors occupy
4704 bytes, an exact multiple of 32; odd counts are rejected before submission
or G1 ownership. There is no padding, extra sector read, hidden temporary
buffer, or PIO fallback. Explicit PIO remains available for odd raw counts.

Ranges and staged sessions remain cooked-only. The internal direct-chain
constructor now accepts raw pairs and verifies every segment's exact wire
count against its byte accounting, including requeued segments.
Odd raw DMA remains explicitly unsupported (`EINVAL`), with no implicit PIO
tail or extra-sector read. Applications needing odd raw counts can deliberately
select synchronous or queued PIO. Generic reads retain this DMA restriction.
Explicit BIOS APIs accept
configured raw layouts, which must not be silently reinterpreted as cooked.

## Legacy streaming migration (intentional API break)

The five old singleton `cdrom_stream_*` calls and `cdrom_stream_callback_t`
have been removed. Existing programs must deliberately
choose BIOS by adding the `bios_` prefix, or migrate to direct sessions:

| Removed call | Direct-session replacement | Explicit legacy BIOS call |
| --- | --- | --- |
| `cdrom_stream_start` | `cdrom_stream_session_start`, then `cdrom_stream_session_wait_ready` | `cdrom_bios_stream_start` |
| `cdrom_stream_request` | `cdrom_stream_session_transfer_async` | `cdrom_bios_stream_request` |
| `cdrom_stream_progress` | `cdrom_request_get_status` / `cdrom_stream_session_get_status` | `cdrom_bios_stream_progress` |
| `cdrom_stream_set_callback` | Per-transfer `cdrom_request_callback_t` argument | `cdrom_bios_stream_set_callback` |
| `cdrom_stream_stop` | Cancel, wait, and destroy requests/session | `cdrom_bios_stream_stop` |

Direct sessions use explicit finite
sector counts (1..65535), cooked Mode-1/Mode-2 Form-1 formats, nonzero start/idle
timeouts, 32-byte-aligned DMA buffers and sizes, request objects, and callbacks
dispatched in thread context. They do not reproduce legacy PIO streaming,
firmware count sentinels, global callbacks, raw streaming, or progress conventions.
For direct PIO use `gdrom_direct_read_sectors` or
`gdrom_direct_read_sectors_pio_async`. An explicit BIOS stream still uses its
configured BIOS sector format; its callback type is now
`cdrom_bios_stream_callback_t`.

`examples/dreamcast/cdrom/stream` demonstrates the direct lifecycle;
`stream-bios` retains the explicitly named BIOS PIO/DMA demonstration. The
BIOS-selected ISO9660 streaming path and request-worker takeover helper use
the named BIOS calls, preserving their transport rather than crossing into
a direct session. No implicit compatibility macro or symbol hides this choice.

All ordinary convenience defaults covered above now use direct transport.
Raw `cdrom_exec_cmd[_timed]`, `cdrom_request_submit`, and `cdrom_abort_cmd`
remain low-level BIOS command-server interfaces: their command numbers and
parameter blocks are firmware contracts, not backend-neutral operations.

Boot-time drive authorization/initialization is also unchanged. Direct runtime
I/O is not a replacement for the boot ROM. The direct transport remains
experimental pending physical-drive timing, recovery, and media validation;
making it the default does not prove those properties.
