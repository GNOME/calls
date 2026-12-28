/*
 * Copyright (C) 2026 Phosh.mobi e.V
 *
 * SPDX-License-Identifier: GPL-3.0+
 */

#include "calls-record-store.h"


static void
test_record_store_open_and_close (void)
{
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  CallsRecordStore *store = calls_record_store_new ();

  g_signal_connect_swapped (store, "db-done", G_CALLBACK (g_main_loop_quit), loop);

  g_main_loop_run (loop);

  while (calls_record_store_is_busy (store))
    g_main_context_iteration (NULL, TRUE);

  g_assert_finalize_object (store);
}

int
main (int argc, char *argv[])
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/Calls/record-store/open_and_close", test_record_store_open_and_close);

  return g_test_run ();
}
