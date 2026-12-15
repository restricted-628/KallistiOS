# G2 DMA state and ownership

KOS already provided four G2 DMA channels and width-specific PIO helpers. This
topic preserves the existing transfer entry point while making its validation,
cache behavior, channel state, and interaction with G2 PIO explicit.

## PIO critical sections

`g2_lock()` now records the suspend register for all four channels, suspends
each channel, and waits for the SH-4/G2 FIFO to drain. `g2_unlock()` restores
each exact value. A PIO access therefore cannot accidentally resume a transfer
which its owner had already suspended, and channel 3 is no longer omitted.
Nested locks compose: the inner lock restores the outer suspended state, and
the outer lock restores the original owner state.

Default Dreamcast startup halts before constructors or `main()` if mandatory
G2 DMA setup fails. Explicit peripheral initialization returns the failure
and releases its sound-memory gate.

## Submission contract

Main-RAM admission uses `HW_MEMSIZE`, independently of the retail/development
board type used to size PVR RAM. A 32 MiB retail RAM mod may submit canonical
upper-bank buffers without pretending it has development-board VRAM or sound
RAM. Cache aliases are still checked separately, and a transfer cannot cross
the detected RAM end. Host range/register tests cover this distinction; real
32 MiB DMA behavior remains a hardware-validation gate.

`g2_dma_transfer()` rejects zero-length, non-32-byte-multiple, oversized,
invalid-direction, and out-of-range transfers. It no longer rounds an invalid
length upward beyond the caller's buffer. A blocking transfer is rejected from
interrupt context.

The root-bus endpoint must cover contiguous system RAM or one PVR-RAM
aperture. With the MMU disabled, P0, P1, P2, and P3 aliases are accepted; with
the MMU enabled, only direct P1/P2 aliases are accepted. Translated P0/P3
mappings cannot be represented by one physical DMA span. Status snapshots
identify system RAM, the 64-bit PVR aperture, or the 32-bit PVR aperture.

The G2 endpoint follows different rules: it is a bus address, not a virtual
SH-4 mapping. Physical addresses such as the AICA RAM window, along with their
ordinary P1/P2/P3 aliases, normalize through the controller's 29-bit address
field even when the MMU is enabled.
The entire external span must stay within G2 Area 0 or Area 5; addresses into
other buses and spans crossing that boundary are rejected before programming.

## Cache and terminal state

Cacheable system-RAM sources are written back before a transfer to G2.
Cacheable system-RAM destinations are invalidated before a transfer from G2
and again only after the engine reaches a terminal state. P2 system RAM and
both PVR-RAM apertures bypass cache maintenance. The caller remains responsible
for excluding rendering, texture upload, or another DMA user of the same PVR
range.

The bridge SRAM window has an additional ownership rule. Every G2 transfer
whose external endpoint falls in that window must be fully contained in a live
SRAM lease. The transfer claims that lease until completion or cancellation.
A simultaneous G1 or G2 DMA anywhere in the bridge SRAM window therefore fails
with `EBUSY`, even on a different lease, instead of relying on undocumented DMA
ordering. Both NETWORK and STAGING owners may authorize either engine. The
claim does not fence autonomous NIC RX/TX; the network driver must coordinate
its own buffers. See [GAPS ownership](gaps-ownership.md).

Every channel exposes a coherent status snapshot containing state, requested
and remaining bytes, sequence, completion/cancellation totals, result, and
callback-pending state. Completion publishes terminal state and wakes the
waiter before invoking the interrupt-context callback. A callback may submit a
new operation on the same channel without the old completion clearing the new
callback state.

Each reserved waiter has its own generation and result slot. Async callback
chains may run and finish before that waiter resumes without consuming its
notification or overwriting its result. A second blocking submission cannot
take the reserved slot (`EBUSY`). No semaphore token is generated when nobody
is waiting; late tokens are drained only when reserving a new wait slot.

`g2_dma_wait()` permits one explicit waiter on an active channel; a legacy
blocking submission already occupies that role. `g2_dma_suspend()`,
`g2_dma_resume()`, and `g2_dma_cancel()` operate on the same channel state.
Cancellation requests stop and reads back the engine busy bit. Only confirmed
idle permits cache invalidation, callback suppression, lease release and
publishing `ECANCELED`. A still-busy engine returns `EBUSY`, retaining all
ownership for retry or natural completion; the call does not spin. Successful
stop acknowledges the channel's pending completion source. Submission also
clears stale completion status and resets the prior suspend request. A delayed
IRQ cannot complete a new operation while its engine is still busy.

A timed wait abandons only the wait role, not DMA or buffer ownership. It uses
one deadline and checks its captured completion before reporting a wait error.

Shutdown fences completion IRQ delivery while active channels are disabled and
their callbacks detached, then releases the exclusive ASIC event claims and
destroys the existing per-channel semaphores. This prevents a completion from
racing shutdown and being published once as success and again as cancellation.
Shutdown refuses any unconsumed waiter (even one already signaled) or a failed
hardware stop, reporting `EBUSY` through the existing void API's errno. The
driver stays initialized for retry with its IRQ claims/semaphores intact;
channels already stopped in that attempt remain cancelled. Callers must stop
and join users before global hardware/ASIC teardown, which cannot safely
continue merely because the local shutdown call returned.
Initialization does not publish readiness until all four event claims and
semaphores exist. Initialization and shutdown must run in thread context, and
overlapping lifecycle changes fail rather than exposing a partially created or
partially destroyed channel set. Channel operations recheck readiness after
fencing IRQ delivery, closing admission races with shutdown.

## Resource cost

The implementation adds fixed bookkeeping for four hardware channels. It does
not allocate heap memory, create threads, reserve transfer buffers, or perform
periodic work. Callers continue to own every DMA buffer.
