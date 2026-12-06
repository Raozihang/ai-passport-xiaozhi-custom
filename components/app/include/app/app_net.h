#pragma once
// Application-layer Wi-Fi owner.
//
// The station is not tied to the voice worker any more: this background task
// connects saved networks at boot and keeps them up across page changes. The
// voice worker borrows a live link; exclusive modes (advertisement AP,
// provisioning, sleep) call app_net_suspend() first. All entry points are
// idempotent and safe to call from the plays worker loop.
void app_net_autostart(void); // enable the manager; starts the background task
void app_net_suspend(void);   // stop background attempts, keep a live link up
void app_net_resume(void);    // restart background attempts after suspend
