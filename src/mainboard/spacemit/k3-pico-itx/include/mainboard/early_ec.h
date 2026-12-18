/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K3_PICO_EARLY_EC_H
#define K3_PICO_EARLY_EC_H
int pico_itx_request_full_fan(void);
int pico_itx_early_cooling_init(void);
int pico_itx_enable_usb_hub(void);
void pico_itx_typec_retimer_init(void);
#endif
