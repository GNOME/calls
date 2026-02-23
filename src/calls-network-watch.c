/*
 * Copyright (C) 2021 Purism SPC
 *
 * This file is part of Calls.
 *
 * Calls is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Calls is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Calls. If not, see <http://www.gnu.org/licenses/>.
 *
 * Author: Evangelos Ribeiro Tzaras <evangelos.tzaras@puri.sm>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 */

#define G_LOG_DOMAIN "CallsNetworkWatch"

#include "calls-network-watch.h"

#include <gio/gio.h>

#include <NetworkManager.h>

/**
 * SECTION:calls-network-watch
 * @short_description: Watches network interfaces via NetworkManager
 * @Title: CallsNetworkWatch
 *
 * The #CallsNetworkWatch uses the NetworkManager D-Bus API to keep
 * track of network interfaces.
 *
 * This allows the sofia SIP stack to bind to the
 * correct interface and can later help in deciding which codec to
 * use for media (e.g. lower bandwidth on a metered connection).
 */


enum {
  PROP_0,
  PROP_IPV4,
  PROP_IPV6,
  PROP_LAST_PROP
};
static GParamSpec *props[PROP_LAST_PROP];

enum {
  NETWORK_CHANGED,
  N_SIGNALS
};
static guint signals[N_SIGNALS];


#define REFRESH_SETTLE_MS 300

struct _CallsNetworkWatch {
  GObject       parent;

  GCancellable *cancellable;

  NMClient     *nm_client;

  char         *ipv4;
  char         *ipv6;

  guint         refresh_id;
};

G_DEFINE_TYPE (CallsNetworkWatch, calls_network_watch, G_TYPE_OBJECT)

static gboolean
address_is_ula (GInetAddress *addr)
{
  const guint8 *bytes;

  /* fc00::/7, NetworkManager's nm_ip6_addr_is_ula () isn't public */
  if (g_inet_address_get_family (addr) != G_SOCKET_FAMILY_IPV6)
    return FALSE;

  bytes = g_inet_address_to_bytes (addr);

  return (bytes[0] & 0xfe) == 0xfc;
}

static gboolean
address_is_shared (GInetAddress *addr)
{
  const guint8 *bytes;

  /* Carrier-grade NAT, 100.64.0.0/10 */
  if (g_inet_address_get_family (addr) != G_SOCKET_FAMILY_IPV4)
    return FALSE;

  bytes = g_inet_address_to_bytes (addr);

  return bytes[0] == 100 && (bytes[1] & 0xc0) == 0x40;
}

static gboolean
address_is_usable (GInetAddress *addr)
{
  return !g_inet_address_get_is_any (addr) &&
         !g_inet_address_get_is_loopback (addr) &&
         !g_inet_address_get_is_link_local (addr) &&
         !g_inet_address_get_is_multicast (addr);
}

/* Prefer globally routable addresses */
static uint
address_priority (GInetAddress *addr)
{
  if (g_inet_address_get_is_site_local (addr) || /* RFC 1918, fec0::/10 */
      address_is_ula (addr) ||
      address_is_shared (addr))
    return 1;

  return 2;
}

static char *
get_best_address (NMIPConfig *cfg)
{
  const GPtrArray *addrs;
  char *best = NULL;
  uint best_priority = 0;

  if (cfg == NULL)
    return NULL;

  addrs = nm_ip_config_get_addresses (cfg);

  for (uint i = 0; i < addrs->len; i++) {
    g_autoptr (GInetAddress) addr = NULL;
    uint priority;
    const char *ip = nm_ip_address_get_address (addrs->pdata[i]);

    addr = g_inet_address_new_from_string (ip);
    if (addr == NULL)
      continue;

    if (!address_is_usable (addr))
      continue;

    priority = address_priority (addr);

    if (best == NULL || priority > best_priority) {
      g_set_str (&best, ip);
      best_priority = priority;
    }
  }

  return best;
}

/* Like the kernel, go by the lowest-metric default route. Unlike the
 * primary connection, this also covers VPNs NetworkManager doesn't manage. */
static NMIPConfig *
get_default_route_config (CallsNetworkWatch *self,
                          gboolean           ipv6)
{
  const GPtrArray *devs = nm_client_get_devices (self->nm_client);
  NMIPConfig *best_cfg = NULL;
  gint64 best_metric = G_MAXINT64;

  for (uint i = 0; i < devs->len; i++) {
    NMDevice *dev = devs->pdata[i];
    NMIPConfig *cfg;
    GPtrArray *routes;

    cfg = ipv6 ? nm_device_get_ip6_config (dev) : nm_device_get_ip4_config (dev);
    if (cfg == NULL)
      continue;

    routes = nm_ip_config_get_routes (cfg);

    for (uint j = 0; j < routes->len; j++) {
      NMIPRoute *route = routes->pdata[j];
      gint64 metric;

      if (nm_ip_route_get_prefix (route) != 0)
        continue;

      metric = nm_ip_route_get_metric (route);
      if (metric < best_metric) {
        best_metric = metric;
        best_cfg = cfg;
      }
    }
  }

  return best_cfg;
}

static char *
pick_address (CallsNetworkWatch *self,
              gboolean           ipv6)
{
  NMIPConfig *cfg = get_default_route_config (self, ipv6);
  NMActiveConnection *primary;

  if (cfg != NULL)
    return get_best_address (cfg);

  /* No default route: fall back to the primary connection */
  primary = nm_client_get_primary_connection (self->nm_client);
  if (primary == NULL)
    return NULL;

  return get_best_address (ipv6 ? nm_active_connection_get_ip6_config (primary) :
                           nm_active_connection_get_ip4_config (primary));
}

static void
refresh_ips (CallsNetworkWatch *self)
{
  g_autofree char *new4 = NULL;
  g_autofree char *new6 = NULL;
  gboolean changed = FALSE;

  /* Keep the addresses while NetworkManager restarts */
  if (!nm_client_get_nm_running (self->nm_client)) {
    g_warning_once ("NetworkManager is not running; network changes will not be detected");
    return;
  }

  g_debug ("Refreshing IP addresses");

  new4 = pick_address (self, FALSE);
  new6 = pick_address (self, TRUE);

  /* Keep the last address while there is none, e.g. when briefly offline */
  if (new4 != NULL && g_set_str (&self->ipv4, new4)) {
    g_debug ("IPv4 address changed to '%s'", new4);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_IPV4]);
    changed = TRUE;
  }
  if (new6 != NULL && g_set_str (&self->ipv6, new6)) {
    g_debug ("IPv6 address changed to '%s'", new6);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_IPV6]);
    changed = TRUE;
  }

  if (changed) {
    g_debug ("Emitting 'network-changed' signal");
    g_signal_emit (self, signals[NETWORK_CHANGED], 0);
  }
}

static void
on_refresh_timeout (gpointer user_data)
{
  CallsNetworkWatch *self = CALLS_NETWORK_WATCH (user_data);

  self->refresh_id = 0;
  refresh_ips (self);
}

/* A network change comes with a burst of notifications, refresh once */
static void
schedule_refresh (CallsNetworkWatch *self)
{
  if (self->refresh_id != 0)
    return;

  self->refresh_id = g_timeout_add_once (REFRESH_SETTLE_MS, on_refresh_timeout, self);
}

/* Address and route changes don't notify on the device, as NetworkManager
 * updates its IP configs in place */
static void
watch_config (CallsNetworkWatch *self,
              NMIPConfig        *cfg)
{
  if (cfg == NULL)
    return;

  /* Don't stack handlers when a device reuses its config object */
  g_signal_handlers_disconnect_by_data (cfg, self);
  g_signal_connect_object (cfg, "notify::addresses",
                           G_CALLBACK (schedule_refresh), self,
                           G_CONNECT_SWAPPED);
  g_signal_connect_object (cfg, "notify::routes",
                           G_CALLBACK (schedule_refresh), self,
                           G_CONNECT_SWAPPED);
}

static void
watch_device_configs (CallsNetworkWatch *self,
                      NMDevice          *device)
{
  watch_config (self, nm_device_get_ip4_config (device));
  watch_config (self, nm_device_get_ip6_config (device));
}

static void
on_device_config_changed (NMDevice   *device,
                          GParamSpec *pspec,
                          gpointer    user_data)
{
  CallsNetworkWatch *self = CALLS_NETWORK_WATCH (user_data);

  watch_device_configs (self, device);
  schedule_refresh (self);
}

static void
watch_device (CallsNetworkWatch *self,
              NMDevice          *device)
{
  g_signal_connect_object (device, "notify::ip4-config",
                           G_CALLBACK (on_device_config_changed), self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (device, "notify::ip6-config",
                           G_CALLBACK (on_device_config_changed), self,
                           G_CONNECT_DEFAULT);
  watch_device_configs (self, device);
}

static void
on_device_added (NMClient          *client,
                 NMDevice          *device,
                 CallsNetworkWatch *self)
{
  watch_device (self, device);
  schedule_refresh (self);
}

static void
on_device_removed (NMClient          *client,
                   NMDevice          *device,
                   CallsNetworkWatch *self)
{
  g_signal_handlers_disconnect_by_data (device, self);
  schedule_refresh (self);
}

static void
on_new_nm_client (GObject      *object,
                  GAsyncResult *res,
                  gpointer      user_data)
{
  CallsNetworkWatch *self;
  NMClient *client;
  const GPtrArray *devs;
  g_autoptr (GError) error = NULL;

  client = NM_CLIENT (g_async_initable_new_finish (G_ASYNC_INITABLE (object),
                                                   res, &error));

  /* self may already be gone when cancelled */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  self = CALLS_NETWORK_WATCH (user_data);
  self->nm_client = client;
  if (self->nm_client == NULL) {
    g_warning ("Failed to create NMClient: %s",
               error != NULL ? error->message : "(no error)");
    return;
  }

  g_signal_connect_object (self->nm_client, "notify::primary-connection",
                           G_CALLBACK (schedule_refresh), self,
                           G_CONNECT_SWAPPED);
  g_signal_connect_object (self->nm_client, "notify::active-connections",
                           G_CALLBACK (schedule_refresh), self,
                           G_CONNECT_SWAPPED);
  g_signal_connect_object (self->nm_client, "notify::nm-running",
                           G_CALLBACK (schedule_refresh), self,
                           G_CONNECT_SWAPPED);
  g_signal_connect_object (self->nm_client, "device-added",
                           G_CALLBACK (on_device_added), self,
                           G_CONNECT_DEFAULT);
  g_signal_connect_object (self->nm_client, "device-removed",
                           G_CALLBACK (on_device_removed), self,
                           G_CONNECT_DEFAULT);

  devs = nm_client_get_devices (self->nm_client);
  for (uint i = 0; i < devs->len; i++)
    watch_device (self, devs->pdata[i]);

  refresh_ips (self);
}

static void
calls_network_watch_get_property (GObject    *object,
                                  guint       property_id,
                                  GValue     *value,
                                  GParamSpec *pspec)
{
  CallsNetworkWatch *self = CALLS_NETWORK_WATCH (object);

  switch (property_id) {
  case PROP_IPV4:
    g_value_set_string (value, calls_network_watch_get_ipv4 (self));
    break;

  case PROP_IPV6:
    g_value_set_string (value, calls_network_watch_get_ipv6 (self));
    break;

  default:
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
    break;
  }
}


static void
calls_network_watch_finalize (GObject *object)
{
  CallsNetworkWatch *self = CALLS_NETWORK_WATCH (object);

  g_debug ("Finalizing CallsNetworkWatch");

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);

  g_clear_handle_id (&self->refresh_id, g_source_remove);
  g_clear_object (&self->nm_client);

  g_free (self->ipv4);
  g_free (self->ipv6);

  G_OBJECT_CLASS (calls_network_watch_parent_class)->finalize (object);
}

static void
calls_network_watch_class_init (CallsNetworkWatchClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = calls_network_watch_get_property;
  object_class->finalize = calls_network_watch_finalize;

  signals[NETWORK_CHANGED] = g_signal_new ("network-changed",
                                           CALLS_TYPE_NETWORK_WATCH,
                                           G_SIGNAL_RUN_LAST,
                                           0,
                                           NULL, NULL, NULL,
                                           G_TYPE_NONE,
                                           0);

  props[PROP_IPV4] =
    g_param_spec_string ("ipv4",
                         "IPv4",
                         "The preferred source address for IPv4",
                         NULL,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);

  props[PROP_IPV6] =
    g_param_spec_string ("ipv6",
                         "IPv6",
                         "The preferred source address for IPv6",
                         NULL,
                         G_PARAM_READABLE | G_PARAM_STATIC_STRINGS | G_PARAM_EXPLICIT_NOTIFY);

  g_object_class_install_properties (object_class, PROP_LAST_PROP, props);
}


static void
calls_network_watch_init (CallsNetworkWatch *self)
{
  g_debug ("Initializing CallsNetworkWatch");

  self->cancellable = g_cancellable_new ();
  /* We only read, so skip the polkit permission checks */
  g_async_initable_new_async (NM_TYPE_CLIENT, G_PRIORITY_DEFAULT,
                              self->cancellable, on_new_nm_client, self,
                              NM_CLIENT_INSTANCE_FLAGS,
                              NM_CLIENT_INSTANCE_FLAGS_NO_AUTO_FETCH_PERMISSIONS,
                              NULL);
}


/**
 * calls_network_watch_get_default:
 *
 * Returns: (transfer none): The shared network watch
 */
CallsNetworkWatch *
calls_network_watch_get_default (void)
{
  static CallsNetworkWatch *instance;

  if (instance == NULL)
    instance = g_object_new (CALLS_TYPE_NETWORK_WATCH, NULL);

  return instance;
}


const char *
calls_network_watch_get_ipv4 (CallsNetworkWatch *self)
{
  g_return_val_if_fail (CALLS_IS_NETWORK_WATCH (self), NULL);

  return self->ipv4;
}


const char *
calls_network_watch_get_ipv6 (CallsNetworkWatch *self)
{
  g_return_val_if_fail (CALLS_IS_NETWORK_WATCH (self), NULL);

  return self->ipv6;
}

