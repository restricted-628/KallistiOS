# Deferred VBlank on fibers

`libfiber_vblank` batches IRQ notifications for callbacks on a scheduled
fiber. It neither creates a thread nor runs app callbacks in the VBlank IRQ.
It requires one [fiber provider](../../notes.md#d02--two-mutually-exclusive-fiber-providers).
Build with `gmake -C addons/libfiber_vblank` from the configured KOS root
and link `-lfiber_vblank`.

- [Caller-scheduled fiber](../../examples/dreamcast/basic/threading/fiber-vblank/):
  wait on a fiber event, clear it, then dispatch the pending count.
- [Service Executor variant](../../examples/dreamcast/basic/threading/fiber-vblank-service/):
  register a persistent service, wake from IRQ, and stop before freeing state.

Use the [ordering and shutdown contract](../../doc/fiber-vblank.md) to decide
which callbacks may be deferred. Work that must happen during blanking still
belongs in a bounded IRQ handler.
