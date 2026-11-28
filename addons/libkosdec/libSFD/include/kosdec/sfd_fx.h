/* Copyright (C) 2026 Joseph Black */
/* Cooperative SfdFx lifetime for an application-owned OIX workspace. */
#ifndef KOSDEC_SFD_FX_H
#define KOSDEC_SFD_FX_H

#include <kosdec/sfd_system.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kfiber;

/* Logical owner dispatch points. Timer work must first be deferred to the
   owner thread. Zero-initialization selects the middleware level. */
enum kosdec_sfd_fx_level {
    KOSDEC_SFD_FX_MIDDLEWARE,
    KOSDEC_SFD_FX_TIMER,
    KOSDEC_SFD_FX_USER_HIGH,
    KOSDEC_SFD_FX_MAIN,
    KOSDEC_SFD_FX_USER_IDLE
};

typedef int (*kosdec_sfd_fx_work_fn)(struct kosdec_sfd_system *system, void *context);

/* The caller supplies an exclusive, qualified OIX decoder workspace scope.
   Acquire returns 0 only once that scope belongs to FX, or positive errno
   with no ownership. Release retires all bound titles and the scope, in
   that order. On failure it retains responsibility for retry. The provider
   owns any global cache transition and before/after KOS shutdown ordering.
   A startup-owned cache mode may remain active until platform shutdown. */
struct kosdec_sfd_fx_config {
    void *stack;
    size_t stack_bytes;
    void *scope;
    int (*acquire)(void *scope);
    int (*release)(void *scope);
};

/* Zero-initialize once. Keep the object and all borrowed storage at stable
   addresses through final finish. Use from the main fiber of one KOS
   thread. Treat fields as private. */
struct kosdec_sfd_fx {
    struct kosdec_sfd_system system;
    struct kosdec_sfd_fx_config config;
    struct kfiber *owner, *worker;
    kosdec_sfd_fx_work_fn work;
    void *work_context;
    int result, switch_error;
    unsigned references;
    enum kosdec_sfd_fx_level level;
    bool busy, scope_live, system_live;
};

/* Set the decoder dispatch level before or between work slices. A paused
   work callback keeps its original level until it returns. */
int kosdec_sfd_fx_set_fiber_level(struct kosdec_sfd_fx *fx, enum kosdec_sfd_fx_level level);

/* Acquire the OIX scope, the owner's field hook, and a cooperative worker
   using the caller stack (KOS fiber alignment and size rules apply).
   Matching nested init shares the first worker. If init fails, finish
   can retry any remaining cleanup. Calls return zero or positive errno. */
int kosdec_sfd_fx_init(struct kosdec_sfd_fx *fx, const struct kosdec_sfd_fx_config *config);

/* Borrow the existing field/presentation system on the owner thread.
   Init and finish it through FX only. Available between worker slices. */
struct kosdec_sfd_system *kosdec_sfd_fx_system(struct kosdec_sfd_fx *fx);

/* Run one decoder or playback slice on the owner thread's worker stack.
   Use the configured logical level. EAGAIN means a different level and
   performs no work. If work switches back to the main fiber before return,
   EINPROGRESS retains the same callback and context until a matching
   dispatch completes it. Keep all borrowed data alive until it returns.
   Zero means the callback returned and work_result is set. The worker
   must reach a safe KOS fiber switch point on return, with no mutex,
   hardware transaction, or temporary FPU state left owned. */
int kosdec_sfd_fx_dispatch(struct kosdec_sfd_fx *fx, enum kosdec_sfd_fx_level level,
    kosdec_sfd_fx_work_fn work, void *context, int *work_result);

/* Drop one reference. Final finish refuses a suspended work callback,
   destroys the worker, unregisters the field hook, and releases the OIX
   scope. A cleanup failure keeps the remaining ownership for retry and
   closes new dispatch. The fiber stack and scope must remain live until
   success. This leaves the thread's main fiber attachment intact. */
int kosdec_sfd_fx_finish(struct kosdec_sfd_fx *fx);

#ifdef __cplusplus
}
#endif
#endif
