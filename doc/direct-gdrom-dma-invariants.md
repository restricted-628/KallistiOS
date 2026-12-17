# Direct GD-ROM DMA invariants

## Status and scope

The direct backend is experimental. It provides post-boot access to the
Dreamcast optical drive without using the BIOS GD command server for each
operation.

The supported public scope is CD and CD-R data. Media outside that scope is not
a supported target and must not be inferred from unused command fields.

This document records implementation invariants and failure rules. It is not a
hardware bring-up guide.

## Ownership

All GD-ROM, G1 ATA, BIOS CD-ROM, direct packet, PIO, and GD-DMA operations
share `g1_bus` ownership.

- A caller must own G1 before selecting a device or touching shared task-file
  state.
- Ownership spans the complete command lifetime, including DMA completion,
  cache maintenance, error collection, and recovery.
- No path may continue after `g1_bus_lock*()` fails.
- A latched G1 fault fails future ownership attempts with `EIO` until the
  subsystem is safely reinitialized.
- The optical drive is the master device; the external ATA path remains the
  slave-device client.

Releasing ownership while GD DMA is active permits another G1 client to touch
the bus during a transfer. That is a subsystem fault, not a recoverable queue
collision.

## Command and DMA sequencing

A direct DMA read follows this order:

1. Validate the FAD, sector count, destination, alignment, and addressability.
2. Acquire G1 ownership and select the optical-drive device.
3. Ensure no prior DMA operation remains active.
4. Prepare the destination cache state.
5. Submit the packet command and reach its data phase.
6. Program the GD-DMA protection, destination, length, direction, and enable
   state in the required order.
7. Start DMA only after every preceding register is coherent.
8. Wait for terminal DMA and command state without polling the firmware server
   concurrently from thread and interrupt contexts.
9. Disable and quiesce DMA before releasing G1.
10. Invalidate the completed destination range before publishing completion.

The implementation must never rewrite destination or length registers while a
transfer is active.

## Address and length rules

Main-RAM spans are sized from `HW_MEMSIZE`, not a fixed 16 MiB limit. Both
the canonical physical image at `0x0c000000` and the existing index-mirror
image at `0x0e000000` use that size. A single request may not wrap between
the images. Retail/development board type continues to govern VRAM capacity;
adding main RAM does not increase VRAM. Software bounds tests do not establish
physical upper-bank GD-ROM DMA correctness on a modified console.

- Ordinary direct DMA destinations must be 32-byte aligned system RAM, PVR RAM, or a
  range inside an explicitly supplied bridge-SRAM lease.
- For retail AICA assets, `gdrom_direct_load_aica` **allocates** the entire
  unpublished destination, DMA-loads it without staging and returns the
  sound offset only on success. This loading-phase operation is not a
  general pointer target or an upload into an existing sound allocation.
  Exclude allocator reset/shutdown, raw G2 initiators and latency-sensitive
  service. Never target playing or DSP-owned samples.
  One deadline of 1–500 ms covers all commands in a load. Each masks normal
  IRQs for its GD data phase, then checks GDST and the SH-4/G2/AICA write
  buffers before restoring IRQs. A stuck engine or posted write takes the
  nonreturning DMA halt path. See the direct-aica example.
- Async loads and fills pin the unpublished wave allocation at submission.
  A direct READ2 session can drain 1–16 complete data sectors per request
  into the next contiguous part of a reservation. Use ordinary RAM for a
  partial file tail. Only successful retirement advances the loaded prefix.
  Wait for the terminal result after cancellation and for callback return
  before destroying the request. Each transfer keeps the same IRQ and
  FIFO restrictions. Real-time refill deadlines remain unverified.
- The opt-in `snd_gdstream` player uses a private write window inside the
  synchronous sound callback. Only the inactive half is eligible. Both stereo
  channels must have fresh positions outside that half. The GD worker checks
  the playback deadline with the full FIFO retirement budget subtracted.
  Each READ2 command releases G1 after one bank. A missed window stops the
  channels before re-priming. Public reservation rules are unchanged.
- System RAM receives cache invalidation before and after DMA. For PVR RAM
  and bridge SRAM, use uncached CPU aliases and keep the span free of cached
  lines through other aliases.
- The documented 8 MiB PVR images at physical `0x06000000` and `0x07000000`
  resolve to the corresponding 64-bit and 32-bit canonical DMA apertures.
  The entire destination span must fit within one image. Images and canonical
  addresses share the same allocation, and the two access layouts can touch
  overlapping bytes. Retain the underlying PVR allocation through completion
  and any callback that uses it.
- With the MMU enabled, destinations must use a direct P1/P2 alias; translated
  P0/P3 mappings are rejected rather than masked into an unrelated range.
- A bridge-SRAM lease is claimed during execution through GD-DMA retirement;
  queued admission does not pin it. The caller must retain the lease and leave
  the destination untouched through request completion and any callback use
  (through await completion for the fiber adapter). Another
  G1/G2 transfer anywhere in that window begins only after the claim retires.
  NETWORK ownership does not prohibit G1 DMA: the network owner may authorize
  it through its lease, while separately coordinating NIC access to the buffer.
  Independent staging cannot acquire the bridge from that owner. See
  [GAPS ownership](gaps-ownership.md).
- Cache aliases are normalized before programming the physical destination.
- Arithmetic uses subtraction-based bounds checks so address and length sums
  cannot wrap.
- Zero-length transfers are rejected before hardware access.
- Each ordinary read command transfers at most sixteen sectors, bounding
  continuous G1 ownership. `gdrom_direct_read_sectors_dma` splits larger
  RAM/VRAM ranges internally, releasing G1 between commands under one absolute
  deadline that includes G1 waits and time between commands.
- `gdrom_direct_read_sectors_dma_async` requeues larger reads at the queue tail
  between commands. Its shared deadline starts at first execution and includes
  subsequent queue time; initial queue residence is excluded. Bounded recovery
  can take additional time for either API.
- `gdrom_direct_read_sectors_dma_gaps` and its `_async` form remain bounded to
  one command of at most sixteen sectors, fitting the lease's available byte
  span. Callers must divide larger GAPS operations. Raw 2352-byte DMA reads
  require even sector counts for an exact 32-byte-aligned transfer length.
- The transport result reports bytes actually transferred before completion
  or failure.
- Requested payload, useful data, and physical I/O remain separate counters
  in asynchronous status.

## Cache coherency

Cache maintenance brackets every cacheable DMA destination:

- invalidate immediately before the command while G1 ownership is held; and
- invalidate again after DMA has stopped and before terminal status is visible.

If DMA cannot be proven stopped, cleanup must not invalidate a range that the
engine may still be writing or return its destination to the caller.

Uncached/P2 destinations bypass cache operations but retain all alignment,
range, ownership, and completion rules.

## Interrupt rules

The shared G1 layer owns the command and DMA interrupt vectors and dispatches
registered clients.

- Interrupt handlers acknowledge hardware and record bounded completion state.
- Interrupt clients wake only the thread which owns the direct command.
- Stale interrupt state is matched against the active DMA operation before it
  can terminate anything.
- Application callbacks normally run on the isolated callback worker. The
  request layer has an exceptional inline fallback if that worker is absent;
  callback-thread isolation is not unconditional on that teardown path.
- Access-during-DMA, illegal-address, and overrun conditions are terminal bus
  faults unless safe quiescence is established.

## Cancellation, timeout, and diagnostic aborts

- Every public transport operation requires a nonzero timeout.
- Queued requests cancel without touching hardware.
- Active cancellation wakes the DMA owner and enters bounded recovery.
- The controlled DMA diagnostic can force an abort after starting Holly.
- A failed stop proceeds to bounded recovery.
- A timeout never becomes an unbounded wait during cleanup.
- Transfer accounting includes only bytes observed before the terminal state.

Terminal request status follows transport cleanup and driver finalization, but
an application callback may still be pending or running. `cdrom_request_wait`
waits for terminal status; `cdrom_request_wait_callback` also waits for callback
return. `cdrom_request_destroy` returns `EBUSY` until both have finished. Keep
callback context and any buffers or leases it uses alive through that return;
cancellation alone permits no reuse. The fiber adapter pumps this retirement
before waking an awaiter; see [targets and scheduling](direct-dma-examples.md).

## Recovery

Recovery is deliberately conservative:

1. Stop issuing new hardware operations.
2. Attempt to disable and quiesce GD DMA.
3. Collect command and drive error state when safe.
4. Soft-reset and reprobe the post-boot drive when permitted.
5. If Holly DMA remains active after the bounded stop wait, disable interrupts
   and the watchdog, mark G1 faulted, and halt without returning. No destination,
   GAPS DMA claim, callback context, or stream storage is released. This applies
   to one-shot reads, stream-transfer failures, and stream teardown.

The fatal path deliberately does not call the ordinary panic/abort routines:
they can return to a loader, which could reuse memory still owned by DMA. It
also avoids logging through potentially blocking or loader-backed services.
The application freezes and requires a manual reset; halting the CPU does not
itself prove that DMA stopped. Errors and cancellations remain recoverable when
DMA stops successfully. A failed drive-command recovery with DMA already idle
still faults G1 and returns an error, rather than taking this fatal path.

The direct backend does not attempt cold-boot optical-drive authorization.

## Staged streaming

A staged session owns the drive while read-ahead data remains in the drive
buffer. Transfers from that buffer use ordinary request objects.

- Every session requires a nonzero idle timeout.
- The timeout bounds application-controlled ownership of G1.
- A closing flag orders timeout/cancellation against concurrent transfer
  publication.
- Transfers bypass the normal command queue because the session already owns
  the drive.
- Session state and transfer progress remain separate.
- Ordinary direct transfers accept system RAM. Use the dedicated AICA
  transfer API with a reservation for wave RAM. Staged sessions do not
  support VRAM or GAPS destinations.
- The optional `fiber_disc_stream_*` adapter lets a child await readiness,
  transfers and terminal retirement while its owner pumps and dispatches.
  Its terminal await also drains adapter transfer callbacks and waits for
  nonblocking session destruction. Read and stream handles still require
  explicit release; do not await other queued disc work while retaining G1.

## ISO9660 integration

The `/cd` filesystem selects one physical backend before its first mount
attempt and keeps that selection fixed until shutdown. Open descriptions and
in-flight requests therefore cannot cross between BIOS and direct transports.

- Whole-sector reads are divided into the same bounded physical commands as
  arbitrary-byte reads and requeue between segments.
- Partial sectors and unaligned destinations use one 32 KiB bounce workspace.
  It is allocated only by the first request which needs it. The serialized
  request worker copies each completed bounce segment into its caller buffer
  before another request can reuse the workspace.
- Async finalizers update descriptor state before terminal completion becomes
  visible. Read adapters without a user callback release their retained file
  description and metadata there; those with a callback retain them until that
  callback returns.
- Directory snapshots retain at most 128 KiB. Each in-flight prefetch may also
  own a transient, sector-rounded image of up to 128 KiB until installation.
- Snapshot identity includes the media generation as well as extent and size.
  Reset or media change clears the list and advances that generation.
- The media-monitor thread is started by the first real `/cd` mount attempt,
  so programs which never use the filesystem reserve no monitor stack.

## Validation requirements

Before a direct-backend change is accepted, it must pass:

- the host packet/response vector test;
- a full warning-clean KOS build;
- direct status and readiness diagnostics;
- bounded PIO reads compared byte-for-byte with the BIOS backend;
- aligned DMA reads with destination guards;
- cancellation, timeout, forced-error, and post-recovery reuse checks;
- BIOS/direct coexistence tests through shared G1 ownership;
- ISO9660 synchronous, asynchronous, unaligned, preseek, directory-prefetch,
  and staged reads;
- dynarec and interpreter emulator runs without an SH-4 exception.

Physical-drive timing, tray behavior, CD-R variability, and cache aliases still
require hardware validation. None of those gates may be converted into a
support claim by emulator-only results.
