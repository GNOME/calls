/*
 * Copyright (C) 2022 Purism SPC
 *
 * SPDX-License-Identifier: GPL-3.0+
 */

#include "calls-settings.h"

#define G_SETTINGS_ENABLE_BACKEND
#include <gio/gsettingsbackend.h>

#include <glib.h>
#include <gio/gio.h>

static void
test_default (void)
{
  g_autoptr (GSettings) gsettings = g_settings_new ("org.gnome.Calls");
  g_autoptr (CallsSettings) calls_settings = NULL;

  g_assert_null (g_settings_get_user_value (gsettings, "autoload-plugins"));
  g_assert_null (g_settings_get_user_value (gsettings, "preferred-audio-codecs"));
  g_assert_null (g_settings_get_user_value (gsettings, "favourite-ring-tone"));

  /* we're testing if CallsSettings has the sideeffect of writing to the settings */
  calls_settings = calls_settings_get_default ();

  g_assert_null (g_settings_get_user_value (gsettings, "autoload-plugins"));
  g_assert_null (g_settings_get_user_value (gsettings, "preferred-audio-codecs"));
  g_assert_null (g_settings_get_user_value (gsettings, "favourite-ring-tone"));
}


static void
test_favourite_ring_tone (void)
{
  CallsSettings *calls_settings = calls_settings_get_default ();
  g_autoptr (GSettings) gsettings = g_settings_new ("org.gnome.Calls");
  const char *ring_tone;
  g_autofree char *gsettings_ring_tone = NULL;

  ring_tone = calls_settings_get_favourite_ring_tone (calls_settings);
  g_assert_cmpstr (ring_tone, ==, "");

  calls_settings_set_favourite_ring_tone (calls_settings, "/tmp/fav-ring-tone.oga");
  ring_tone = calls_settings_get_favourite_ring_tone (calls_settings);
  g_assert_cmpstr (ring_tone, ==, "/tmp/fav-ring-tone.oga");

  gsettings_ring_tone = g_settings_get_string (gsettings, "favourite-ring-tone");
  g_assert_cmpstr (gsettings_ring_tone, ==, "/tmp/fav-ring-tone.oga");
}


int
main (gint   argc,
      gchar *argv[])
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/Calls/Settings/default", test_default);
  g_test_add_func ("/Calls/Settings/favourite_ring_tone", test_favourite_ring_tone);

  return g_test_run ();
}
