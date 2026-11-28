#ifndef KOSDEC_SFD_SYSTEM_INTERNAL_H
#define KOSDEC_SFD_SYSTEM_INTERNAL_H

#include <kosdec/sfd_system.h>

int sfd_system_begin(struct kosdec_sfd_system *system);
bool sfd_system_field(const struct kosdec_sfd_system *system, uint32_t *counter);
void sfd_system_report(const struct kosdec_sfd_system *system,
    enum kosdec_sfd_error_operation operation, size_t slot, int result,
    const char *message);

#endif
