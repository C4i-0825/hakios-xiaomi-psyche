#ifndef HAKIOS_INSTALLATION_INVENTORY_H
#define HAKIOS_INSTALLATION_INVENTORY_H

#include <CoreFoundation/CoreFoundation.h>
#include <stddef.h>
#include <stdint.h>

/* Serialize complete installation proxy reply frames into the TLS buffer. */
size_t installation_inventory_reply(CFDictionaryRef, uint8_t *, size_t);

/* Restore persisted third-party apps from /private/var/hakios_apps into /var/jb/Applications. */
void installation_inventory_restore_persisted(void);

/* Start localhost 127.0.0.1:62099 root helper for on-device local IPA installation. */
void installation_inventory_start_local_server(void);

#endif
