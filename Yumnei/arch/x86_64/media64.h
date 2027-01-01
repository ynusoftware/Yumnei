#ifndef YUMNEI_MEDIA64_H
#define YUMNEI_MEDIA64_H
#include <stddef.h>
#include <stdint.h>

/* Removable-media block devices behind mntu: "cd0" is an ATAPI CD/DVD drive
   on any IDE channel (2048-byte sectors), "usb0" is the first USB mass
   storage (Bulk-Only Transport) device found behind an xHCI host
   controller (512-byte sectors unless READ CAPACITY says otherwise).
   Reads are byte-addressed like the iso9660 callback. */
typedef int (*yn_media_read_fn)(void *context, uint32_t offset, void *buffer,
                                size_t length);
enum { YN_MEDIA_CD = 1, YN_MEDIA_USB = 2 };
/* Open a device by name ("cd0"/"usb0"). Returns 0 with the read callback,
   context, kind and size set; -2 if no such drive/media is present. */
int yn_media_open(const char *name, yn_media_read_fn *read, void **context,
                  int *kind, uint32_t *size);
/* Raw IDE/AHCI optical-drive probe dump for cdchk. */
int yn_cdchk(char *out, size_t cap);
/* Presence probes used by dvls / the /ydv device namespace. */
int yn_media_cd_present(void);
int yn_media_usb_present(void);
int yn_media_read(void *context, uint32_t offset, void *buffer, size_t length);
#endif
