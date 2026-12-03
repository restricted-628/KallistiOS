#include <kosdec/sfd_pvr_fx.h>
#include <kos/fiber.h>
#include "system_mock.h"
#include "../src/system_internal.h"

#include <assert.h>
#include <errno.h>
#include <stdalign.h>
#include <stdio.h>
#include <ucontext.h>

/* A real stackful host continuation with bounded failure injections. */
struct kfiber {
    ucontext_t machine;
    kfiber_entry_t entry;
    void *data;
    void *stack;
    size_t bytes;
    bool live;
};

static struct kfiber root, child;
static struct kfiber *current;
static unsigned created, destroyed;
static int create_error, destroy_error, enter_error, return_error;

kfiber_t *fiber_attach(void) {
    if(!current)
        current = &root;
    return &root;
}

kfiber_t *fiber_current(void) {
    return current;
}

kfiber_t *fiber_main(void) {
    return &root;
}

static void run_child(void) {
    assert(current == &child);
    child.entry(child.data);
    current = &root;
}

kfiber_t *fiber_create(void *stack, size_t bytes, kfiber_entry_t entry, void *data) {
    assert(current == &root && !child.live);
    if(create_error) {
        errno = create_error;
        return NULL;
    }
    child = (struct kfiber){.entry = entry, .data = data, .stack = stack,
        .bytes = bytes, .live = true};
    assert(!getcontext(&child.machine));
    child.machine.uc_stack.ss_sp = stack;
    child.machine.uc_stack.ss_size = bytes;
    child.machine.uc_link = &root.machine;
    makecontext(&child.machine, run_child, 0);
    ++created;
    return &child;
}

int fiber_switch(kfiber_t *to) {
    assert(current && current != to && child.live);
    int error = to == &child ? enter_error : return_error;
    if(error) {
        errno = error;
        return -1;
    }
    struct kfiber *from = current;
    current = to;
    assert(!swapcontext(&from->machine, &to->machine) && current == from);
    return 0;
}

int fiber_destroy(kfiber_t *fiber) {
    assert(current == &root && fiber == &child && child.live);
    if(destroy_error) {
        errno = destroy_error;
        return -1;
    }
    child.live = false;
    ++destroyed;
    return 0;
}

struct scope {
    struct kosdec_sfd_fx *fx;
    unsigned acquisitions, attempts, releases;
    int acquire_error, release_error;
    bool held, suspend;
    unsigned steps, completed;
};

static int acquire(void *context) {
    struct scope *scope = context;
    assert(current == &root && !scope->held && !child.live);
    assert(kosdec_sfd_fx_finish(scope->fx) == EBUSY);
    ++scope->acquisitions;
    if(scope->acquire_error)
        return scope->acquire_error;
    scope->held = true;
    return 0;
}

static int release(void *context) {
    struct scope *scope = context;
    assert(current == &root && scope->held && !child.live);
    assert(sfd_test_adds == sfd_test_removes);
    assert(kosdec_sfd_fx_finish(scope->fx) == EBUSY);
    ++scope->attempts;
    if(scope->release_error)
        return scope->release_error;
    scope->held = false;
    ++scope->releases;
    return 0;
}

static int slice(struct kosdec_sfd_system *system, void *context) {
    struct scope *scope = context;
    volatile unsigned stack_value = 89;
    assert(current == &child && scope->held && !sfd_test_in_irq);
    uintptr_t frame = (uintptr_t)__builtin_frame_address(0);
    assert(frame >= (uintptr_t)child.stack && frame - (uintptr_t)child.stack < child.bytes);
    assert(system == &scope->fx->system);
    assert(kosdec_sfd_fx_finish(scope->fx) == EPERM);
    assert(kosdec_sfd_fx_set_fiber_level(scope->fx, KOSDEC_SFD_FX_MAIN) == EPERM);
    ++scope->steps;
    if(scope->suspend) {
        assert(!sfd_system_begin(system));
        assert(!fiber_switch(fiber_main()));
        assert(stack_value == 89 && current == &child && scope->held && system->servicing);
        system->servicing = false;
    }
    ++scope->completed;
    return -47;
}

static alignas(32) unsigned char stack[64 * 1024];

static int bind_error;
static void *bound_buffer;
static alignas(32) unsigned char vertex_buffer[384];

int kosdec_sfd_pvr_set_vertex_buffer(pvr_list_t list, void *buffer, size_t bytes,
    void **previous) {
    assert(list == PVR_LIST_OP_POLY && buffer == vertex_buffer &&
           bytes == sizeof(vertex_buffer) && !previous);
    if(bind_error) {
        errno = bind_error;
        return -1;
    }
    bound_buffer = buffer;
    return 0;
}

static void checked_pvr_lifetime(void) {
    struct kosdec_sfd_pvr_fx owner = {0};
    struct kosdec_sfd_pvr_scene scene = {0};
    struct scope scope = {.fx = &owner.fx};
    struct kosdec_sfd_fx_config config = {
        .stack = stack, .stack_bytes = sizeof(stack), .scope = &scope,
        .acquire = acquire, .release = release
    };
    assert(kosdec_sfd_pvr_fx_init(&owner, &config, &scene, PVR_LIST_OP_POLY,
        vertex_buffer + 1, sizeof(vertex_buffer)) == EINVAL && !scope.acquisitions);
    scene.open = true;
    assert(kosdec_sfd_pvr_fx_init(&owner, &config, &scene, PVR_LIST_OP_POLY,
        vertex_buffer, sizeof(vertex_buffer)) == EBUSY && !scope.acquisitions);
    scene.open = false;
    bind_error = EBUSY;
    scope.release_error = EAGAIN;
    assert(kosdec_sfd_pvr_fx_init(&owner, &config, &scene, PVR_LIST_OP_POLY,
        vertex_buffer, sizeof(vertex_buffer)) == EBUSY && scope.held);
    assert(!owner.scene && !bound_buffer && !kosdec_sfd_fx_system(&owner.fx));
    assert(kosdec_sfd_pvr_fx_finish(&owner) == EAGAIN && scope.held);
    scope.release_error = 0;
    assert(!kosdec_sfd_pvr_fx_finish(&owner) && !scope.held);
    bind_error = 0;
    assert(!kosdec_sfd_pvr_fx_init(&owner, &config, &scene, PVR_LIST_OP_POLY,
        vertex_buffer, sizeof(vertex_buffer)));
    assert(owner.scene == &scene && bound_buffer == vertex_buffer && scope.held);
    assert(kosdec_sfd_fx_system(&owner.fx));
    scene.open = true;
    assert(kosdec_sfd_pvr_fx_finish(&owner) == EBUSY && child.live && scope.held);
    scene.open = false;
    scope.release_error = EAGAIN;
    assert(kosdec_sfd_pvr_fx_finish(&owner) == EAGAIN && owner.scene == &scene && scope.held);
    scope.release_error = 0;
    assert(!kosdec_sfd_pvr_fx_finish(&owner) && !scope.held && !owner.scene);
    assert(bound_buffer == vertex_buffer && sfd_test_adds == sfd_test_removes);
    puts("SFD PVR FX PASS checked bind, open scene, cleanup retry and caller buffer lifetime");
}

int main(void) {
    struct kosdec_sfd_fx fx = {0};
    struct scope scope = {.fx = &fx};
    struct kosdec_sfd_fx_config config = {
        .stack = stack, .stack_bytes = sizeof(stack), .scope = &scope,
        .acquire = acquire, .release = release
    };

    assert(!kosdec_sfd_fx_finish(&fx));
    assert(kosdec_sfd_fx_set_fiber_level(&fx, (enum kosdec_sfd_fx_level)99) == EINVAL);
    assert(!kosdec_sfd_fx_set_fiber_level(&fx, KOSDEC_SFD_FX_MAIN));

    scope.acquire_error = ENOTSUP;
    assert(kosdec_sfd_fx_init(&fx, &config) == ENOTSUP && !scope.held && !sfd_test_adds);
    assert(!kosdec_sfd_fx_finish(&fx) && !scope.attempts);
    scope.acquire_error = 0;
    sfd_test_add_error = ENOMEM;
    assert(kosdec_sfd_fx_init(&fx, &config) == ENOMEM && scope.releases == 1);
    sfd_test_add_error = 0;
    create_error = ENOMEM;
    sfd_test_remove_error = EIO;
    assert(kosdec_sfd_fx_init(&fx, &config) == ENOMEM && scope.held && sfd_test_adds == 1);
    assert(!kosdec_sfd_fx_system(&fx) && kosdec_sfd_fx_init(&fx, &config) == EBUSY);
    assert(kosdec_sfd_fx_finish(&fx) == EIO && scope.held && scope.releases == 1);
    sfd_test_remove_error = 0;
    create_error = 0;
    assert(!kosdec_sfd_fx_finish(&fx) && scope.releases == 2 && sfd_test_removes == 1);

    assert(!kosdec_sfd_fx_init(&fx, &config));
    assert(!kosdec_sfd_fx_init(&fx, &config) && scope.acquisitions == 4 && created == 1);
    struct kosdec_sfd_system *system = kosdec_sfd_fx_system(&fx);
    assert(system);
    assert(!kosdec_sfd_fx_finish(&fx) && child.live && sfd_test_removes == 1);
    int result = 5;
    assert(!sfd_system_begin(system));
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_MAIN, slice, &scope, &result) ==
        EBUSY && result == 5 && !scope.steps);
    system->servicing = false;
    sfd_test_in_irq = true;
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_MAIN, slice, &scope, &result) == EPERM);
    sfd_test_in_irq = false;
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_MIDDLEWARE, slice, &scope, &result) ==
        EAGAIN && result == 5 && !scope.steps);
    enter_error = EBUSY;
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_MAIN, slice, &scope, &result) ==
        EBUSY && result == 5 && !scope.steps);
    enter_error = 0;
    sfd_test_field();
    assert(!kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_MAIN, slice, &scope, &result) &&
        scope.completed == 1 && result == -47);

    assert(!kosdec_sfd_fx_set_fiber_level(&fx, KOSDEC_SFD_FX_USER_IDLE));
    scope.suspend = true;
    result = 17;
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_USER_IDLE, slice, &scope, &result) ==
        EINPROGRESS && scope.steps == 2 && scope.completed == 1 && result == 17);
    assert(kosdec_sfd_fx_finish(&fx) == EBUSY && child.live);
    assert(!kosdec_sfd_fx_system(&fx));
    assert(kosdec_sfd_fx_set_fiber_level(&fx, KOSDEC_SFD_FX_MAIN) == EBUSY);
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_USER_IDLE, slice, NULL, &result) == EBUSY);
    enter_error = EBUSY;
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_USER_IDLE, slice, &scope, &result) == EBUSY);
    enter_error = 0;
    assert(!kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_USER_IDLE, slice, &scope, &result) &&
        scope.completed == 2 && result == -47);

    destroy_error = EBUSY;
    assert(kosdec_sfd_fx_finish(&fx) == EBUSY && child.live && scope.held);
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_USER_IDLE, slice, &scope, &result) == EINVAL);
    assert(!kosdec_sfd_fx_system(&fx));
    destroy_error = 0;
    sfd_test_remove_error = EIO;
    assert(kosdec_sfd_fx_finish(&fx) == EIO && !child.live && scope.held && destroyed == 1);
    sfd_test_remove_error = 0;
    scope.release_error = EAGAIN;
    assert(kosdec_sfd_fx_finish(&fx) == EAGAIN && scope.held && sfd_test_removes == 2);
    scope.release_error = 0;
    assert(!kosdec_sfd_fx_finish(&fx) && scope.releases == 3 && destroyed == 1);

    scope.suspend = false;
    assert(!kosdec_sfd_fx_init(&fx, &config) && created == 2);
    return_error = EIO;
    result = 7;
    assert(kosdec_sfd_fx_dispatch(&fx, KOSDEC_SFD_FX_USER_IDLE, slice, &scope, &result) ==
        EIO && scope.completed == 3 && result == 7);
    assert(!kosdec_sfd_fx_finish(&fx) && destroyed == 2 && scope.releases == 4);
    assert(sfd_test_adds == sfd_test_removes && !scope.held);

    checked_pvr_lifetime();
    puts("SFD FX PASS scope ownership, field hook, level admission, real stack yield and checked retry");
    return 0;
}
