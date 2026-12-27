/* ESP-IDF's USB host library as usbmidi_hw.c sees it, with a script behind it
 * instead of a bus: host-tests/test_usbmidi.c.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef USB_STUB_H
#define USB_STUB_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define esp_err_to_name(e) ((e) ? "error" : "ok")
typedef struct fake_dev *usb_device_handle_t;
typedef struct fake_client *usb_host_client_handle_t;
typedef enum { USB_TRANSFER_STATUS_COMPLETED, USB_TRANSFER_STATUS_ERROR, USB_TRANSFER_STATUS_TIMED_OUT, USB_TRANSFER_STATUS_CANCELED,
               USB_TRANSFER_STATUS_STALL, USB_TRANSFER_STATUS_OVERFLOW, USB_TRANSFER_STATUS_SKIPPED, USB_TRANSFER_STATUS_NO_DEVICE } usb_transfer_status_t;
typedef struct usb_transfer_s {
    uint8_t *data_buffer;
    int num_bytes, actual_num_bytes;
    usb_device_handle_t device_handle;
    uint8_t bEndpointAddress;
    usb_transfer_status_t status;
    void (*callback)(struct usb_transfer_s *);
    void *context;
} usb_transfer_t;
typedef struct { uint8_t bLength, bDescriptorType; uint16_t wTotalLength; } usb_config_desc_t;
typedef struct { uint16_t idVendor, idProduct; } usb_device_desc_t;
typedef struct { uint8_t bLength, bDescriptorType; uint16_t wData[32]; } usb_str_desc_t;
typedef struct { const usb_str_desc_t *str_desc_product; } usb_device_info_t;
typedef enum { USB_HOST_CLIENT_EVENT_NEW_DEV, USB_HOST_CLIENT_EVENT_DEV_GONE } usb_host_client_event_t;
typedef struct { usb_host_client_event_t event; union { struct { uint8_t address; } new_dev; struct { usb_device_handle_t dev_hdl; } dev_gone; }; } usb_host_client_event_msg_t;
typedef void (*usb_host_client_event_cb_t)(const usb_host_client_event_msg_t *, void *);
typedef struct { bool is_synchronous; int max_num_event_msg; struct { usb_host_client_event_cb_t client_event_callback; void *callback_arg; } async; } usb_host_client_config_t;
esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out);
esp_err_t usb_host_client_deregister(usb_host_client_handle_t c);
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, uint32_t ticks);
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out);
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d);
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out);
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out);
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out);
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t itf, uint8_t alt);
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t itf);
esp_err_t usb_host_transfer_alloc(size_t n, int iso, usb_transfer_t **out);
esp_err_t usb_host_transfer_free(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit(usb_transfer_t *t);
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep);
#endif
