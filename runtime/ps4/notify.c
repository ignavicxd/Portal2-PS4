// On-screen PS4 notifications (fork PS4): progress and errors the player sees
// even when the session log cannot be written. Console only (libkernel).
#include "main_ps4.h"
#include <orbis/libkernel.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void ps4_notify(const char *format, ...) {
    OrbisNotificationRequest request;
    memset(&request, 0, sizeof(request));
    va_list args;
    va_start(args, format);
    vsnprintf(request.message, sizeof(request.message), format, args);
    va_end(args);
    request.type = NotificationRequest;
    request.targetId = -1;
    request.useIconImageUri = 1;
    snprintf(request.iconUri, sizeof(request.iconUri), "cxml://psnotification/tex_default_icon_notification");
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
    fprintf(stderr, "[notify] %s\n", request.message);
}
