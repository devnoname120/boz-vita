#ifndef BOZ_RESOURCE_OVERLAY_H
#define BOZ_RESOURCE_OVERLAY_H

#include "marmalade/s3e_vita.h"

#ifdef __cplusplus
extern "C" {
#endif

void boz_resource_overlay_after_file_read(const S3eVitaFileReadEvent *event);

#ifdef __cplusplus
}
#endif

#endif
