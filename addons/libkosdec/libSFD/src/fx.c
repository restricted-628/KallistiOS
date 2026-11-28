/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_fx.h>
#include <kos/fiber.h>
#include <kos/irq.h>
#include <errno.h>
#include <limits.h>

static int check_owner(const struct kosdec_sfd_fx *fx) {
    if(!fx)
        return EINVAL;
    if(irq_inside_int() || (fx->owner && fiber_current() != fx->owner))
        return EPERM;
    return fx->busy ? EBUSY : 0;
}

static bool valid_level(enum kosdec_sfd_fx_level level) {
    return (unsigned)level <= KOSDEC_SFD_FX_USER_IDLE;
}

int kosdec_sfd_fx_set_fiber_level(struct kosdec_sfd_fx *fx, enum kosdec_sfd_fx_level level) {
    int result = check_owner(fx);
    if(result)
        return result;
    if(!valid_level(level))
        return EINVAL;
    if(fx->work || fx->system.servicing || (fx->owner && !fx->references))
        return EBUSY;
    fx->level = level;
    return 0;
}

static void worker_entry(void *context) {
    struct kosdec_sfd_fx *fx = context;
    for(;;) {
        fx->result = fx->work(&fx->system, fx->work_context);
        fx->work = NULL;
        fx->work_context = NULL;
        if(fiber_switch(fx->owner) < 0) {
            fx->switch_error = errno;
            return;
        }
    }
}

static int retire(struct kosdec_sfd_fx *fx) {
    if(fx->worker) {
        if(fiber_destroy(fx->worker) < 0)
            return errno;
        fx->worker = NULL;
    }
    if(fx->system_live) {
        int result = kosdec_sfd_system_finish(&fx->system);
        if(result)
            return result;
        fx->system_live = false;
    }
    if(fx->scope_live) {
        int result = fx->config.release(fx->config.scope);
        if(result)
            return result;
    }
    *fx = (struct kosdec_sfd_fx){.level = fx->level};
    return 0;
}

int kosdec_sfd_fx_init(struct kosdec_sfd_fx *fx, const struct kosdec_sfd_fx_config *config) {
    int result = check_owner(fx);
    if(result)
        return result;
    if(!config || !config->stack || config->stack_bytes < KOS_FIBER_STACK_MIN ||
       !config->acquire || !config->release || !valid_level(fx->level))
        return EINVAL;
    if(fx->owner) {
        const struct kosdec_sfd_fx_config *current = &fx->config;
        if(!fx->references || fx->work || fx->system.servicing || fx->switch_error ||
           current->stack != config->stack || current->stack_bytes != config->stack_bytes ||
           current->scope != config->scope || current->acquire != config->acquire ||
           current->release != config->release)
            return EBUSY;
        if(fx->references == UINT_MAX)
            return EOVERFLOW;
        ++fx->references;
        return 0;
    }

    struct kfiber *owner = fiber_attach();
    if(!owner)
        return errno;
    if(fiber_current() != owner)
        return EPERM;
    fx->owner = owner;
    fx->config = *config;
    fx->busy = true;
    result = fx->config.acquire(fx->config.scope);
    if(!result) {
        fx->scope_live = true;
        result = kosdec_sfd_system_init(&fx->system);
    }
    if(!result) {
        fx->system_live = true;
        fx->worker = fiber_create(fx->config.stack, fx->config.stack_bytes, worker_entry, fx);
        if(!fx->worker)
            result = errno;
    }
    if(result)
        (void)retire(fx);
    else
        fx->references = 1;
    fx->busy = false;
    return result;
}

struct kosdec_sfd_system *kosdec_sfd_fx_system(struct kosdec_sfd_fx *fx) {
    return !check_owner(fx) && fx->references && !fx->work && !fx->system.servicing
        ? &fx->system : NULL;
}

int kosdec_sfd_fx_dispatch(struct kosdec_sfd_fx *fx, enum kosdec_sfd_fx_level level,
    kosdec_sfd_fx_work_fn work, void *context, int *work_result) {
    int result = check_owner(fx);
    if(result)
        return result;
    if(!fx->references || !work || !work_result || !valid_level(level))
        return EINVAL;
    if(fx->switch_error)
        return fx->switch_error;
    if(level != fx->level)
        return EAGAIN;
    bool resume = fx->work != NULL;
    if(resume ? fx->work != work || fx->work_context != context : fx->system.servicing)
        return EBUSY;
    fx->work = work;
    fx->work_context = context;
    fx->busy = true;
    if(fiber_switch(fx->worker) < 0) {
        result = errno;
        if(!resume) {
            fx->work = NULL;
            fx->work_context = NULL;
        }
    } else if(fx->work) {
        result = EINPROGRESS;
    } else if(fx->switch_error) {
        result = fx->switch_error;
    } else {
        *work_result = fx->result;
    }
    fx->busy = false;
    return result;
}

int kosdec_sfd_fx_finish(struct kosdec_sfd_fx *fx) {
    int result = check_owner(fx);
    if(result || !fx->owner)
        return result;
    if(fx->work || fx->system.servicing)
        return EBUSY;
    if(fx->references > 1) {
        --fx->references;
        return 0;
    }
    fx->references = 0;
    fx->busy = true;
    result = retire(fx);
    fx->busy = false;
    return result;
}
