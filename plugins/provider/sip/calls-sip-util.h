/*
 * Copyright (C) 2021-2022 Purism SPC
 *               2026 Phosh.mobi e.V.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Author: Evangelos Ribeiro Tzaras <devrtz@fortysixandtwo.eu>
 */


#pragma once

#include <sofia-sip/nua.h>
#include <sofia-sip/sdp.h>
#include <glib-object.h>

typedef struct {
  su_home_t  home[1];
  su_root_t *root;
} CallsSipContext;

typedef struct {
  nua_handle_t    *register_handle;
  nua_handle_t    *call_handle;
  CallsSipContext *context;
} CallsSipHandles;

#define CALLS_SIP_DEFAULT_DTMF_PT 101

/**
 * SipEngineState:
 * @SIP_ENGINE_NULL: Not initialized
 * @SIP_ENGINE_INITIALIZING: Need to complete initialization
 * @SIP_ENGINE_ERROR: Unrecoverable/Unhandled sofia-sip error
 * @SIP_ENGINE_READY: Ready for operation
 */
typedef enum {
  SIP_ENGINE_NULL = 0,
  SIP_ENGINE_INITIALIZING,
  SIP_ENGINE_ERROR,
  SIP_ENGINE_READY,
} SipEngineState;

/**
 * SipMediaEncryption:
 * @SIP_MEDIA_ENCRYPTION_NONE: Don't encrypt media streams
 * @SIP_MEDIA_ENCRYPTION_PREFERRED: Prefer using encryption, but also allow unencrypted media
 * @SIP_MEDIA_ENCRYPTION_FORCED: Force using encryption, drop unencrypted calls
 */
typedef enum {
  SIP_MEDIA_ENCRYPTION_NONE = 0,
  SIP_MEDIA_ENCRYPTION_PREFERRED,
  SIP_MEDIA_ENCRYPTION_FORCED,
} SipMediaEncryption;


gboolean    calls_sip_util_check_sips            (const char *addr);
gboolean    calls_sip_util_check_ipv6            (const char *host);
const char *calls_sip_util_get_protocol_prefix   (const char *protocol);
gboolean    calls_sip_util_protocol_is_valid     (const char *protocol);
gboolean    calls_sip_util_pt_is_dynamic_mapping (int pt);
int         calls_sip_util_char_to_dtmf_event_no (const char c);

char       *calls_sip_util_get_sdp               (const char *own_ip,
                                                  int         rtp_port,
                                                  int         rtcp_port,
                                                  int         dtmf_pt,
                                                  GList      *crypto_attributes,
                                                  GList      *codecs);
GList      *calls_sip_util_get_codecs_from_sdp   (sdp_media_t *sdp_media, int *dtmf_pt);
