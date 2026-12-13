/*
 * Copyright (C) 2024 SUSE Software Solutions Germany GmbH
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://www.gnu.org/licenses/>.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Written by:
 *     Joan Torres <joan.torres@suse.com>
 */

#include "config.h"

#include <glib/gstdio.h>
#include <stdint.h>

#include "backends/meta-virtual-monitor.h"
#include "clutter/clutter/clutter-color-transform-private.h"
#include "clutter/clutter/clutter-color-pipeline.h"
#include "core/window-private.h"
#include "meta-test/meta-context-test.h"
#include "tests/meta-test-utils.h"
#include "tests/meta-wayland-test-driver.h"
#include "tests/meta-wayland-test-utils.h"
#include "wayland/meta-wayland-surface-private.h"

#define TEST_COLOR_EPSILON 0.0001f

static MetaContext *test_context;
static MetaVirtualMonitor *virtual_monitor;
static MetaWaylandTestDriver *test_driver;

static void
wait_for_sync_point (unsigned int sync_point)
{
  meta_wayland_test_driver_wait_for_sync_point (test_driver, sync_point);
}

static void
emit_sync_event (unsigned int sync_point)
{
  meta_wayland_test_driver_emit_sync_event (test_driver, sync_point);
}

static ClutterColorState *
get_window_color_state (MetaWindow *window)
{
  MetaWaylandSurface *surface;
  MetaSurfaceActor *surface_actor;

  surface = meta_window_get_wayland_surface (window);

  if (surface->color_state)
    return surface->color_state;

  surface_actor = meta_wayland_surface_get_actor (surface);

  return clutter_actor_get_color_state (CLUTTER_ACTOR (surface_actor));
}

static void
check_windows_luminance (ClutterColorState *scrgb,
                         ClutterColorState *pq)
{
  ClutterContext *context = clutter_color_state_get_context (scrgb);
  ClutterColorTransform *transform;
  ClutterColorPipeline *pipeline;
  /* Independent ST 2084 reference values for 80, 203 and 1000 cd/m². */
  const float levels[] = { 1.0f, 2.5375f, 12.5f };
  const float expected[] = { 0.4858568f, 0.5806889f, 0.7518271f };

  g_assert_cmpint (clutter_color_state_required_format (scrgb), ==,
                   CLUTTER_ENCODING_REQUIRED_FORMAT_FP16);
  transform = clutter_color_transform_from_color_states (context, scrgb, pq, 0);
  pipeline = clutter_color_transform_get_pipeline (transform);

  for (int i = 0; i < G_N_ELEMENTS (levels); i++)
    {
      float pixel[] = { levels[i], levels[i], levels[i], 1.0f };

      clutter_color_pipeline_do_transform (pipeline, pixel, 1);
      for (int c = 0; c < 3; c++)
        g_assert_cmpfloat_with_epsilon (pixel[c], expected[i], 0.0002f);
      g_assert_cmpfloat (pixel[3], ==, 1.0f);
    }
}

static void
color_management (void)
{
  MetaWaylandTestClient *wayland_test_client;
  g_autoptr (ClutterColorState) scrgb = NULL;
  MetaWindow *test_window;
  ClutterColorState *color_state;
  ClutterColorStateParams *color_state_params;
  ClutterColorStateIcc *color_state_icc;
  const ClutterColorimetry *colorimetry;
  const ClutterEOTF *eotf;
  const ClutterLuminance *lum;
  const ClutterColorMasteringMetadata *mastering;
  const MtkAnonymousFile *file;

  wayland_test_client = meta_wayland_test_client_new (test_context,
                                                      "color-management");

  test_window = meta_wait_for_client_window (test_context, "color-management");

  wait_for_sync_point (0);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
  g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_SRGB);
  eotf = clutter_color_state_params_get_eotf (color_state_params);
  g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_NAMED);
  g_assert_cmpuint (eotf->tf_name, ==, CLUTTER_TRANSFER_FUNCTION_GAMMA22);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpuint (lum->type, ==, CLUTTER_LUMINANCE_TYPE_DERIVED);
  emit_sync_event (0);

  wait_for_sync_point (1);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
  g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_BT2020);
  eotf = clutter_color_state_params_get_eotf (color_state_params);
  g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_NAMED);
  g_assert_cmpuint (eotf->tf_name, ==, CLUTTER_TRANSFER_FUNCTION_PQ);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpuint (lum->type, ==, CLUTTER_LUMINANCE_TYPE_EXPLICIT);
  g_assert_cmpfloat (lum->mastering_max, ==, lum->max);
  g_assert_cmpfloat_with_epsilon (lum->min, 0.005f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->max, lum->min + 10000.0f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->ref, 303.0f, TEST_COLOR_EPSILON);
  emit_sync_event (1);

  wait_for_sync_point (2);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
  g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_SRGB);
  eotf = clutter_color_state_params_get_eotf (color_state_params);
  g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_NAMED);
  g_assert_cmpuint (eotf->tf_name, ==, CLUTTER_TRANSFER_FUNCTION_SRGB_PIECEWISE);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpuint (lum->type, ==, CLUTTER_LUMINANCE_TYPE_EXPLICIT);
  g_assert_cmpfloat (lum->mastering_max, ==, lum->max);
  g_assert_cmpfloat_with_epsilon (lum->min, 0.2f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->max, 80.0f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->ref, 70.0f, TEST_COLOR_EPSILON);
  emit_sync_event (2);

  wait_for_sync_point (3);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_PRIMARIES);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->r_x, 0.64f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->r_y, 0.33f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->g_x, 0.30f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->g_y, 0.60f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->b_x, 0.15f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->b_y, 0.06f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->w_x, 0.34567f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (colorimetry->primaries->w_y, 0.35850f, TEST_COLOR_EPSILON);
  eotf = clutter_color_state_params_get_eotf (color_state_params);
  g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_GAMMA);
  g_assert_cmpfloat_with_epsilon (eotf->gamma_exp, 2.5f, TEST_COLOR_EPSILON);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpuint (lum->type, ==, CLUTTER_LUMINANCE_TYPE_DERIVED);
  emit_sync_event (3);

  wait_for_sync_point (4);
  color_state = get_window_color_state (test_window);
  g_assert_true (CLUTTER_IS_COLOR_STATE_ICC (color_state));
  color_state_icc = CLUTTER_COLOR_STATE_ICC (color_state);

  file = clutter_color_state_icc_get_file (color_state_icc);
  g_assert_nonnull (file);
  emit_sync_event (4);

  wait_for_sync_point (5);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
  g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_BT2020);
  mastering = clutter_color_state_params_get_mastering_metadata (color_state_params);
  g_assert_true (mastering->has_primaries);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.r_x, 0.64f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.r_y, 0.33f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.g_x, 0.30f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.g_y, 0.60f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.b_x, 0.15f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.b_y, 0.06f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.w_x, 0.34567f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (mastering->primaries.w_y, 0.35850f, TEST_COLOR_EPSILON);
  g_assert_true (mastering->has_luminance);
  g_assert_cmpfloat_with_epsilon (mastering->min_lum, 0.005f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat (mastering->max_lum, ==, 1000.0f);
  g_assert_true (mastering->has_max_cll);
  g_assert_cmpfloat (mastering->max_cll, ==, 1000.0f);
  g_assert_true (mastering->has_max_fall);
  g_assert_cmpfloat (mastering->max_fall, ==, 400.0f);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpfloat (lum->mastering_max, ==, 1000.0f);
  emit_sync_event (5);

  wait_for_sync_point (6);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
  g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_SRGB);
  eotf = clutter_color_state_params_get_eotf (color_state_params);
  g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_NAMED);
  g_assert_cmpuint (eotf->tf_name, ==, CLUTTER_TRANSFER_FUNCTION_LINEAR);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpuint (lum->type, ==, CLUTTER_LUMINANCE_TYPE_EXPLICIT);
  g_assert_cmpfloat_with_epsilon (lum->min, 0.0f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->max, 80.0f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->ref, 203.0f, TEST_COLOR_EPSILON);
  mastering = clutter_color_state_params_get_mastering_metadata (color_state_params);
  g_assert_true (mastering->has_primaries);
  scrgb = g_object_ref (color_state);
  emit_sync_event (6);

  wait_for_sync_point (7);
  color_state = get_window_color_state (test_window);
  color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
  colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
  g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
  g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_BT2020);
  eotf = clutter_color_state_params_get_eotf (color_state_params);
  g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_NAMED);
  g_assert_cmpuint (eotf->tf_name, ==, CLUTTER_TRANSFER_FUNCTION_PQ);
  lum = clutter_color_state_params_get_luminance (color_state_params);
  g_assert_cmpuint (lum->type, ==, CLUTTER_LUMINANCE_TYPE_EXPLICIT);
  g_assert_cmpfloat_with_epsilon (lum->min, 0.0f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->max, lum->min + 10000.0f, TEST_COLOR_EPSILON);
  g_assert_cmpfloat_with_epsilon (lum->ref, 203.0f, TEST_COLOR_EPSILON);
  mastering = clutter_color_state_params_get_mastering_metadata (color_state_params);
  g_assert_true (mastering->has_primaries);
  g_assert_false (mastering->has_luminance);
  g_assert_false (mastering->has_max_cll);
  g_assert_false (mastering->has_max_fall);
  check_windows_luminance (scrgb, color_state);
  emit_sync_event (7);

  for (int i = 0; i < 2; i++)
    {
      wait_for_sync_point (8 + i);
      color_state = get_window_color_state (test_window);
      color_state_params = CLUTTER_COLOR_STATE_PARAMS (color_state);
      colorimetry = clutter_color_state_params_get_colorimetry (color_state_params);
      g_assert_cmpuint (colorimetry->type, ==, CLUTTER_COLORIMETRY_TYPE_COLORSPACE);
      g_assert_cmpuint (colorimetry->colorspace, ==, CLUTTER_COLORSPACE_BT2020);
      eotf = clutter_color_state_params_get_eotf (color_state_params);
      g_assert_cmpuint (eotf->type, ==, CLUTTER_EOTF_TYPE_NAMED);
      g_assert_cmpuint (eotf->tf_name, ==, CLUTTER_TRANSFER_FUNCTION_HLG);
      lum = clutter_color_state_params_get_luminance (color_state_params);
      g_assert_cmpfloat_with_epsilon (lum->min, i ? 0.01f : 0.005f, TEST_COLOR_EPSILON);
      g_assert_cmpfloat (lum->max, ==, i ? 800.0f : 1000.0f);
      g_assert_cmpfloat (lum->ref, ==, i ? 180.0f : 203.0f);
      emit_sync_event (8 + i);
    }

  meta_wayland_test_client_finish (wayland_test_client);
}

static void
on_before_tests (void)
{
  MetaWaylandCompositor *compositor =
    meta_context_get_wayland_compositor (test_context);

  test_driver = meta_wayland_test_driver_new (compositor);

  virtual_monitor = meta_create_test_monitor (test_context,
                                              640, 480, 60.0);
}

static void
on_after_tests (void)
{
  g_clear_object (&virtual_monitor);
  g_clear_object (&test_driver);
}

static void
init_tests (void)
{
  g_test_add_func ("/wayland/color-management",
                   color_management);
}

int
main (int   argc,
      char *argv[])
{
  g_autoptr (MetaContext) context = NULL;

  g_setenv ("MUTTER_DEBUG_COLOR_MANAGEMENT_PROTOCOL", "1", TRUE);

  context = meta_create_test_context (META_CONTEXT_TEST_TYPE_HEADLESS,
                                      META_CONTEXT_TEST_FLAG_NO_X11);
  g_assert_true (meta_context_configure (context, &argc, &argv, NULL));

  test_context = context;

  init_tests ();

  g_signal_connect (context, "before-tests",
                    G_CALLBACK (on_before_tests), NULL);
  g_signal_connect (context, "after-tests",
                    G_CALLBACK (on_after_tests), NULL);

  return meta_context_test_run_tests (META_CONTEXT_TEST (context),
                                      META_TEST_RUN_FLAG_NONE);
}
