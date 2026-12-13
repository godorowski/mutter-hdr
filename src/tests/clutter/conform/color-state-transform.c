#include <fcntl.h>
#include <glib/gstdio.h>
#include <lcms2.h>
#include <sys/mman.h>

#include "clutter-mutter.h"
#include "clutter/clutter/clutter-color-transform-private.h"
#include "clutter/clutter/clutter-color-pipeline.h"
#include "tests/clutter-test-utils.h"

#define COLOR_TRANSFORM_EPSILON 0.05f
#define COLOR_TRANSFORM_EPSILON_ICC 0.055f

typedef struct _TestColor
{
  float r, g, b, a;
} TestColor;

static TestColor test_colors[] = {
  { 0.0f,   0.0f,  0.0f,  1.0f },
  { 1.0f,   0.0f,  0.0f,  1.0f },
  { 0.0f,   1.0f,  0.0f,  1.0f },
  { 0.0f,   0.0f,  1.0f,  1.0f },
  { 1.0f,   1.0f,  1.0f,  1.0f },
  { 0.22f,  0.33f, 0.44f, 1.0f },
  { 0.88f,  0.66f, 0.5f,  1.0f },
  { 0.0f,   0.66f, 0.44f, 1.0f },
  { 0.166f, 0.0f,  0.93f, 1.0f },
  { 0.99f,  0.75f, 0.0f,  1.0f },
  { 1.0f,   0.5f,  0.25f, 0.5f },
  { 1.0f,   1.0f,  1.0f,  0.9f },
  { 1.0f,   1.0f,  1.0f,  0.5f },
  { 1.0f,   1.0f,  1.0f,  0.3f },
  { 1.0f,   1.0f,  1.0f,  0.1f },
};

#define ACTOR_SIZE 10.0f

static ClutterColorState *
create_icc_color_state (const char *icc_filename)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autofree char *icc_path = NULL;
  g_autofd int srgb_icc_fd = -1;
  struct stat stat = { 0 };
  uint8_t *icc_bytes;
  uint32_t icc_size;
  ClutterColorState *color_state;

  icc_path = g_build_filename (g_getenv ("TEST_DATADIR"),
                               "icc-profiles",
                               icc_filename,
                               NULL);

  g_assert_true (g_file_test (icc_path, G_FILE_TEST_EXISTS));

  srgb_icc_fd = open (icc_path, O_RDONLY);
  g_assert_cmpint (srgb_icc_fd, !=, -1);

  fstat (srgb_icc_fd, &stat);
  icc_size = stat.st_size;
  g_assert_cmpuint (icc_size, >, 0);

  icc_bytes = mmap (NULL, icc_size, PROT_READ, MAP_PRIVATE, srgb_icc_fd, 0);
  g_assert_true (icc_bytes != MAP_FAILED);

  color_state = clutter_color_state_icc_new (context,
                                             icc_bytes,
                                             icc_size,
                                             NULL);
  g_assert_nonnull (color_state);

  munmap (icc_bytes, icc_size);

  return color_state;
}

static cmsInt32Number
a2b_sampler_16bit (const cmsUInt16Number in[],
                   cmsUInt16Number       out[],
                   void                 *cargo)
{
  cmsHTRANSFORM xform = cargo;
  cmsDoTransform (xform, in, out, 1);
  return TRUE;
}

static ClutterColorState *
create_clut_icc_color_state (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) color_state = NULL;
  cmsHPROFILE srgb_profile;
  cmsHPROFILE xyz_profile;
  cmsHPROFILE clut_profile;
  cmsHTRANSFORM to_pcs, from_pcs;
  cmsPipeline *a2b, *b2a;
  cmsStage *clut_stage;
  int grid_points = 17;
  cmsUInt32Number profile_size = 0;
  g_autofree void *profile_data = NULL;

  srgb_profile = cmsCreate_sRGBProfile ();
  xyz_profile = cmsCreateXYZProfile ();

  to_pcs = cmsCreateTransform (srgb_profile, TYPE_RGB_16,
                               xyz_profile, TYPE_XYZ_16,
                               INTENT_RELATIVE_COLORIMETRIC, 0);
  g_assert_nonnull (to_pcs);
  from_pcs = cmsCreateTransform (xyz_profile, TYPE_XYZ_16,
                                 srgb_profile, TYPE_RGB_16,
                                 INTENT_RELATIVE_COLORIMETRIC, 0);
  g_assert_nonnull (from_pcs);

  clut_profile = cmsCreateProfilePlaceholder (NULL);
  cmsSetProfileVersion (clut_profile, 2.4);
  cmsSetDeviceClass (clut_profile, cmsSigDisplayClass);
  cmsSetColorSpace (clut_profile, cmsSigRgbData);
  cmsSetPCS (clut_profile, cmsSigXYZData);

  cmsWriteTag (clut_profile, cmsSigMediaWhitePointTag,
               cmsReadTag (srgb_profile, cmsSigMediaWhitePointTag));

  /* A2B0: device RGB → PCS XYZ */
  a2b = cmsPipelineAlloc (NULL, 3, 3);
  clut_stage = cmsStageAllocCLut16bit (NULL, grid_points, 3, 3, NULL);
  cmsStageSampleCLut16bit (clut_stage, a2b_sampler_16bit, to_pcs, 0);
  cmsPipelineInsertStage (a2b, cmsAT_END, clut_stage);
  cmsWriteTag (clut_profile, cmsSigAToB0Tag, a2b);
  cmsPipelineFree (a2b);

  /* B2A0: PCS XYZ → device RGB */
  b2a = cmsPipelineAlloc (NULL, 3, 3);
  clut_stage = cmsStageAllocCLut16bit (NULL, grid_points, 3, 3, NULL);
  cmsStageSampleCLut16bit (clut_stage, a2b_sampler_16bit, from_pcs, 0);
  cmsPipelineInsertStage (b2a, cmsAT_END, clut_stage);
  cmsWriteTag (clut_profile, cmsSigBToA0Tag, b2a);
  cmsPipelineFree (b2a);

  cmsDeleteTransform (to_pcs);
  cmsDeleteTransform (from_pcs);
  cmsCloseProfile (srgb_profile);
  cmsCloseProfile (xyz_profile);

  g_assert_true (cmsSaveProfileToMem (clut_profile, NULL, &profile_size));
  g_assert_cmpuint (profile_size, >, 0);
  profile_data = g_malloc (profile_size);
  g_assert_true (cmsSaveProfileToMem (clut_profile, profile_data, &profile_size));
  cmsCloseProfile (clut_profile);

  {
    g_autoptr (GError) error = NULL;
    color_state = clutter_color_state_icc_new (context,
                                               profile_data,
                                               profile_size,
                                               &error);
    g_assert_no_error (error);
    g_assert_nonnull (color_state);
  }

  return g_steal_pointer (&color_state);
}

static GList *
create_actors (ClutterActor *stage)
{
  GList *actors = NULL;

  const CoglColor black = { 0, 0, 0, UINT8_MAX };
  ClutterActor *background = clutter_actor_new ();
  clutter_actor_set_background_color (background, &black);
  clutter_actor_set_size (background,
                          G_N_ELEMENTS (test_colors) * ACTOR_SIZE,
                          ACTOR_SIZE);
  clutter_actor_set_position (background, 0.0f, 0.0f);
  clutter_actor_add_child (stage, background);

  actors = g_list_prepend (actors, background);

  for (int i = 0; i < G_N_ELEMENTS (test_colors); i++)
    {
      const CoglColor color = {
        (uint8_t) (test_colors[i].r * UINT8_MAX),
        (uint8_t) (test_colors[i].g * UINT8_MAX),
        (uint8_t) (test_colors[i].b * UINT8_MAX),
        (uint8_t) (test_colors[i].a * UINT8_MAX),
      };

      ClutterActor *actor = clutter_actor_new ();
      clutter_actor_set_background_color (actor, &color);
      clutter_actor_set_size (actor, ACTOR_SIZE, ACTOR_SIZE);
      clutter_actor_set_position (actor, i * ACTOR_SIZE, 0.0f);
      clutter_actor_add_child (background, actor);

      actors = g_list_prepend (actors, actor);
    }

  return actors;
}

static void
actors_set_color_state (GList             *actors,
                        ClutterColorState *color_state)
{
  GList *l;

  for (l = actors; l; l = l->next)
    {
      ClutterActor *actor = l->data;
      clutter_actor_set_color_state (actor, color_state);
    }
}

static void
stage_view_set_color_state (ClutterStageView  *stage_view,
                            ClutterColorState *color_state)
{
  g_autoptr (ClutterColorState) view_color_state = NULL;

  view_color_state = clutter_color_state_get_blending (color_state, FALSE);

  clutter_stage_view_set_color_state (stage_view, view_color_state);
  clutter_stage_view_set_output_color_state (stage_view, color_state);
}

static ClutterStageView *
get_stage_view (ClutterActor *stage)
{
  GList *l;

  l = clutter_stage_peek_stage_views (CLUTTER_STAGE (stage));

  return l->data;
}

static void
view_painted_cb (ClutterStage     *stage,
                 ClutterStageView *view,
                 MtkRegion        *redraw_clip,
                 ClutterFrame     *frame,
                 gpointer          data)
{
  gboolean *was_painted = data;

  *was_painted = TRUE;
}

static void
wait_for_paint (ClutterActor *stage)
{
  gboolean was_painted = FALSE;
  int handler_id;

  clutter_actor_show (stage);

  handler_id = g_signal_connect_after (stage, "paint-view",
                                       G_CALLBACK (view_painted_cb),
                                       &was_painted);

  while (!was_painted)
    g_main_context_iteration (NULL, FALSE);

  g_signal_handler_disconnect (stage, handler_id);
}

static gboolean
validate_one_transform (CoglFramebuffer *fb,
                        int              x,
                        float           *cpu_color,
                        TestColor       *test_color,
                        const char      *name)
{
  float shader_color[4];

  cogl_framebuffer_read_pixels (fb,
                                x, 0, 1, 1,
                                COGL_PIXEL_FORMAT_RGBA_FP_32323232_PRE,
                                (uint8_t *) shader_color);

  if (!G_APPROX_VALUE (cpu_color[0],
                       shader_color[0],
                       COLOR_TRANSFORM_EPSILON) ||
      !G_APPROX_VALUE (cpu_color[1],
                       shader_color[1],
                       COLOR_TRANSFORM_EPSILON) ||
      !G_APPROX_VALUE (cpu_color[2],
                       shader_color[2],
                       COLOR_TRANSFORM_EPSILON))
    {
      g_test_message ("Failed %s color transform:\n"
                      "input  (%.5f, %.5f, %.5f, %.5f)\n"
                      "cpu    (%.5f, %.5f, %.5f)\n"
                      "shader (%.5f, %.5f, %.5f)\n"
                      "diff   (%.5f, %.5f, %.5f)\n",
                      name,
                      test_color->r, test_color->g, test_color->b,
                      test_color->a,
                      cpu_color[0], cpu_color[1], cpu_color[2],
                      shader_color[0], shader_color[1], shader_color[2],
                      ABS (cpu_color[0] - shader_color[0]),
                      ABS (cpu_color[1] - shader_color[1]),
                      ABS (cpu_color[2] - shader_color[2]));

      return FALSE;
    }

  return TRUE;
}

static void
validate_transform (ClutterActor      *stage,
                    ClutterColorState *src_color_state,
                    ClutterColorState *blend_color_state,
                    ClutterColorState *output_color_state)
{
  ClutterContext *context = clutter_color_state_get_context (src_color_state);
  ClutterStageView *view = get_stage_view (stage);
  CoglFramebuffer *output_fb = clutter_stage_view_get_onscreen (view);
  CoglFramebuffer *blend_fb = clutter_stage_view_get_framebuffer (view);
  ClutterColorTransform *src_to_blend_transform = NULL;
  ClutterColorTransform *blend_to_output_transform = NULL;
  ClutterColorTransform *src_to_output_transform;
  ClutterColorPipeline *pipeline;
  float cpu_color[4];
  gboolean transform_passed;

  if (blend_color_state)
    {
      src_to_blend_transform =
        clutter_color_transform_from_color_states (context, src_color_state,
                                                   blend_color_state, 0);
      blend_to_output_transform =
        clutter_color_transform_from_color_states (context, blend_color_state,
                                                   output_color_state, 0);
    }

  src_to_output_transform =
    clutter_color_transform_from_color_states (context, src_color_state,
                                               output_color_state, 0);

  for (int i = 0; i < G_N_ELEMENTS (test_colors); i++)
    {
      if (blend_color_state)
        {
          /* Start unpremultiplied */
          cpu_color[0] = test_colors[i].r;
          cpu_color[1] = test_colors[i].g;
          cpu_color[2] = test_colors[i].b;
          cpu_color[3] = 1.0f;

          pipeline =
            clutter_color_transform_get_pipeline (src_to_blend_transform);
          clutter_color_pipeline_do_transform (pipeline, cpu_color, 1);

          /* Premultiply */
          cpu_color[0] *= test_colors[i].a;
          cpu_color[1] *= test_colors[i].a;
          cpu_color[2] *= test_colors[i].a;

          transform_passed = validate_one_transform (blend_fb,
                                                     (int) (i * ACTOR_SIZE),
                                                     cpu_color,
                                                     test_colors + i,
                                                     "source -> blend");
          g_assert_true (transform_passed);

          pipeline =
            clutter_color_transform_get_pipeline (blend_to_output_transform);
          clutter_color_pipeline_do_transform (pipeline, cpu_color, 1);

          transform_passed = validate_one_transform (output_fb,
                                                     (int) (i * ACTOR_SIZE),
                                                     cpu_color,
                                                     test_colors + i,
                                                     "blend -> output");
          g_assert_true (transform_passed);
        }

      if (test_colors[i].a == 1.0f)
        {
          cpu_color[0] = test_colors[i].r;
          cpu_color[1] = test_colors[i].g;
          cpu_color[2] = test_colors[i].b;
          cpu_color[3] = 1.0f;

          pipeline =
            clutter_color_transform_get_pipeline (src_to_output_transform);
          clutter_color_pipeline_do_transform (pipeline, cpu_color, 1);

          transform_passed = validate_one_transform (output_fb,
                                                     (int) (i * ACTOR_SIZE),
                                                     cpu_color,
                                                     test_colors + i,
                                                     "source -> output");
          g_assert_true (transform_passed);
        }
    }
}

static void
color_state_transform_icc_to_params (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) src_color_state = NULL;
  ClutterColorState *blend_color_state = NULL;
  g_autoptr (ClutterColorState) target_color_state = NULL;
  ClutterStageView *stage_view;
  ClutterActor *stage;
  GList *actors;

  stage = clutter_test_get_stage ();

  src_color_state = create_icc_color_state ("sRGB.icc");
  actors = create_actors (stage);
  actors_set_color_state (actors, src_color_state);

  target_color_state =
    clutter_color_state_params_new (context,
                                    CLUTTER_COLORSPACE_BT2020,
                                    CLUTTER_TRANSFER_FUNCTION_PQ);
  stage_view = get_stage_view (stage);
  stage_view_set_color_state (stage_view, target_color_state);
  blend_color_state =
    clutter_stage_view_get_color_state (stage_view);

  wait_for_paint (stage);

  validate_transform (stage, src_color_state, blend_color_state,
                      target_color_state);

  g_list_free_full (actors, (GDestroyNotify) clutter_actor_destroy);
}

static void
color_state_transform_params_to_icc (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) src_color_state = NULL;
  ClutterColorState *blend_color_state = NULL;
  g_autoptr (ClutterColorState) target_color_state = NULL;
  ClutterStageView *stage_view;
  ClutterActor *stage;
  GList *actors;

  stage = clutter_test_get_stage ();

  src_color_state =
    clutter_color_state_params_new (context,
                                    CLUTTER_COLORSPACE_SRGB,
                                    CLUTTER_TRANSFER_FUNCTION_GAMMA22);
  actors = create_actors (stage);
  actors_set_color_state (actors, src_color_state);

  target_color_state = create_icc_color_state ("sRGB.icc");
  stage_view = get_stage_view (stage);
  stage_view_set_color_state (stage_view, target_color_state);
  blend_color_state =
    clutter_stage_view_get_color_state (stage_view);

  wait_for_paint (stage);

  validate_transform (stage, src_color_state, blend_color_state,
                      target_color_state);

  g_list_free_full (actors, (GDestroyNotify) clutter_actor_destroy);
}

static void
color_state_transform_icc_to_icc (void)
{
  g_autoptr (ClutterColorState) src_color_state = NULL;
  ClutterColorState *blend_color_state = NULL;
  g_autoptr (ClutterColorState) target_color_state = NULL;
  ClutterStageView *stage_view;
  ClutterActor *stage;
  GList *actors;

  stage = clutter_test_get_stage ();

  src_color_state = create_icc_color_state ("vx239-calibrated.icc");
  actors = create_actors (stage);
  actors_set_color_state (actors, src_color_state);

  target_color_state = create_icc_color_state ("sRGB.icc");
  stage_view = get_stage_view (stage);
  stage_view_set_color_state (stage_view, target_color_state);
  blend_color_state =
    clutter_stage_view_get_color_state (stage_view);

  wait_for_paint (stage);

  validate_transform (stage, src_color_state, blend_color_state,
                      target_color_state);

  g_list_free_full (actors, (GDestroyNotify) clutter_actor_destroy);
}

static void
color_state_transform_params_to_params (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) src_color_state = NULL;
  ClutterColorState *blend_color_state = NULL;
  g_autoptr (ClutterColorState) output_color_state = NULL;
  ClutterStageView *stage_view;
  ClutterActor *stage;
  GList *actors;

  stage = clutter_test_get_stage ();

  src_color_state =
    clutter_color_state_params_new (context,
                                    CLUTTER_COLORSPACE_SRGB,
                                    CLUTTER_TRANSFER_FUNCTION_GAMMA22);
  actors = create_actors (stage);
  actors_set_color_state (actors, src_color_state);

  output_color_state =
    clutter_color_state_params_new (context,
                                    CLUTTER_COLORSPACE_BT2020,
                                    CLUTTER_TRANSFER_FUNCTION_PQ);
  stage_view = get_stage_view (stage);
  stage_view_set_color_state (stage_view, output_color_state);
  blend_color_state =
    clutter_stage_view_get_color_state (stage_view);

  wait_for_paint (stage);

  validate_transform (stage, src_color_state, blend_color_state,
                      output_color_state);

  g_list_free_full (actors, (GDestroyNotify) clutter_actor_destroy);
}

static void
color_state_transform_bt2020_to_bt2020 (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) src_color_state = NULL;
  g_autoptr (ClutterColorState) output_color_state = NULL;
  ClutterStageView *stage_view;
  ClutterActor *stage;
  GList *actors;

  stage = clutter_test_get_stage ();

  src_color_state =
    clutter_color_state_params_new_full (context,
                                         CLUTTER_COLORSPACE_BT2020,
                                         CLUTTER_TRANSFER_FUNCTION_GAMMA22,
                                         NULL,
                                         -1.0f,
                                         0.005f,
                                         203.0f,
                                         203.0f,
                                         -1.0f);
  actors = create_actors (stage);
  actors_set_color_state (actors, src_color_state);

  output_color_state =
    clutter_color_state_params_new (context,
                                    CLUTTER_COLORSPACE_BT2020,
                                    CLUTTER_TRANSFER_FUNCTION_PQ);
  stage_view = get_stage_view (stage);
  stage_view_set_color_state (stage_view, output_color_state);

  wait_for_paint (stage);

  validate_transform (stage, src_color_state, NULL, output_color_state);

  g_list_free_full (actors, (GDestroyNotify) clutter_actor_destroy);
}

typedef enum _ColorStateType
{
  COLOR_STATE_TYPE_PARAMS,
  COLOR_STATE_TYPE_ICC,
  COLOR_STATE_TYPE_ICC_CLUT,
} ColorStateType;

typedef struct _TransformTestCase
{
  const char *name;
  ColorStateType src_type;
  union {
    struct {
      ClutterColorspace colorspace;
      ClutterTransferFunction tf;
    } params;
    const char *icc_filename;
  } src;
  ColorStateType target_type;
  union {
    struct {
      ClutterColorspace colorspace;
      ClutterTransferFunction tf;
    } params;
    const char *icc_filename;
  } target;
} TransformTestCase;

static TransformTestCase test_cases[] = {
  {
    .name = "ICC sRGB to ICC vx239",
    .src_type = COLOR_STATE_TYPE_ICC,
    .src.icc_filename = "sRGB.icc",
    .target_type = COLOR_STATE_TYPE_ICC,
    .target.icc_filename = "vx239-calibrated.icc",
  },
  {
    .name = "sRGB identity",
    .src_type = COLOR_STATE_TYPE_PARAMS,
    .src.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
    .target_type = COLOR_STATE_TYPE_PARAMS,
    .target.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
  },
  {
    .name = "sRGB to BT2020/PQ",
    .src_type = COLOR_STATE_TYPE_PARAMS,
    .src.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
    .target_type = COLOR_STATE_TYPE_PARAMS,
    .target.params = {
      .colorspace = CLUTTER_COLORSPACE_BT2020,
      .tf = CLUTTER_TRANSFER_FUNCTION_PQ,
    },
  },
  {
    .name = "ICC sRGB to PARAMS sRGB",
    .src_type = COLOR_STATE_TYPE_ICC,
    .src.icc_filename = "sRGB.icc",
    .target_type = COLOR_STATE_TYPE_PARAMS,
    .target.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
  },
  {
    .name = "PARAMS sRGB to ICC sRGB",
    .src_type = COLOR_STATE_TYPE_PARAMS,
    .src.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
    .target_type = COLOR_STATE_TYPE_ICC,
    .target.icc_filename = "sRGB.icc",
  },
  {
    .name = "ICC CLUT to PARAMS sRGB",
    .src_type = COLOR_STATE_TYPE_ICC_CLUT,
    .target_type = COLOR_STATE_TYPE_PARAMS,
    .target.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
  },
  {
    .name = "PARAMS sRGB to ICC CLUT",
    .src_type = COLOR_STATE_TYPE_PARAMS,
    .src.params = {
      .colorspace = CLUTTER_COLORSPACE_SRGB,
      .tf = CLUTTER_TRANSFER_FUNCTION_GAMMA22,
    },
    .target_type = COLOR_STATE_TYPE_ICC_CLUT,
  },
  {
    .name = "ICC CLUT to ICC sRGB",
    .src_type = COLOR_STATE_TYPE_ICC_CLUT,
    .target_type = COLOR_STATE_TYPE_ICC,
    .target.icc_filename = "sRGB.icc",
  },
};

static ClutterColorState *
create_test_color_state (ClutterContext          *context,
                         ColorStateType           type,
                         ClutterColorspace        colorspace,
                         ClutterTransferFunction  tf,
                         const char              *icc_filename)
{
  switch (type)
    {
    case COLOR_STATE_TYPE_PARAMS:
      return clutter_color_state_params_new (context, colorspace, tf);
    case COLOR_STATE_TYPE_ICC:
      return create_icc_color_state (icc_filename);
    case COLOR_STATE_TYPE_ICC_CLUT:
      return create_clut_icc_color_state ();
    }

  g_assert_not_reached ();
}

static void
test_cpu_transform (TransformTestCase *test_case)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) src_color_state = NULL;
  g_autoptr (ClutterColorState) target_color_state = NULL;
  ClutterColorTransform *transform;
  ClutterColorPipeline *color_pipeline;

  src_color_state = create_test_color_state (context,
                                             test_case->src_type,
                                             test_case->src.params.colorspace,
                                             test_case->src.params.tf,
                                             test_case->src.icc_filename);
  target_color_state = create_test_color_state (context,
                                                test_case->target_type,
                                                test_case->target.params.colorspace,
                                                test_case->target.params.tf,
                                                test_case->target.icc_filename);

  transform = clutter_color_transform_from_color_states (context,
                                                         src_color_state,
                                                         target_color_state,
                                                         CLUTTER_COLOR_STATE_TRANSFORM_OPAQUE);
  color_pipeline = clutter_color_transform_get_pipeline (transform);

  for (int i = 0; i < G_N_ELEMENTS (test_colors); i++)
    {
      float pipeline_result[4];

      pipeline_result[0] = test_colors[i].r;
      pipeline_result[1] = test_colors[i].g;
      pipeline_result[2] = test_colors[i].b;
      pipeline_result[3] = test_colors[i].a;
      clutter_color_pipeline_do_transform (color_pipeline,
                                           pipeline_result,
                                           1);

      g_assert_true (isfinite (pipeline_result[0]));
      g_assert_true (isfinite (pipeline_result[1]));
      g_assert_true (isfinite (pipeline_result[2]));
    }
}

static void
color_pipeline_vs_color_state_cpu (void)
{
  for (int i = 0; i < G_N_ELEMENTS (test_cases); i++)
    test_cpu_transform (&test_cases[i]);
}

static void
test_shader_transform (TransformTestCase *test_case)
{
  ClutterContext *context = clutter_test_get_context ();
  ClutterBackend *backend = clutter_test_get_backend ();
  CoglContext *cogl_context = clutter_backend_get_cogl_context (backend);
  g_autoptr (ClutterColorState) src_color_state = NULL;
  g_autoptr (ClutterColorState) target_color_state = NULL;
  ClutterColorTransform *transform;
  g_autoptr (CoglPipeline) pipeline1 = NULL;
  g_autoptr (CoglPipeline) pipeline2 = NULL;
  g_autoptr (CoglOffscreen) offscreen1 = NULL;
  g_autoptr (CoglOffscreen) offscreen2 = NULL;
  g_autoptr (CoglTexture) texture1 = NULL;
  g_autoptr (CoglTexture) texture2 = NULL;
  g_autoptr (GError) error = NULL;
  CoglFramebuffer *fb1, *fb2;
  ClutterColorPipeline *color_pipeline;
  int n_colors = G_N_ELEMENTS (test_colors);
  float epsilon;

  src_color_state = create_test_color_state (context,
                                             test_case->src_type,
                                             test_case->src.params.colorspace,
                                             test_case->src.params.tf,
                                             test_case->src.icc_filename);
  target_color_state = create_test_color_state (context,
                                                test_case->target_type,
                                                test_case->target.params.colorspace,
                                                test_case->target.params.tf,
                                                test_case->target.icc_filename);

  /* Create textures and framebuffers */
  texture1 = cogl_texture_2d_new_with_format (cogl_context,
                                              n_colors, 1,
                                              COGL_PIXEL_FORMAT_RGBA_FP_32323232);
  offscreen1 = cogl_offscreen_new_with_texture (texture1);
  fb1 = COGL_FRAMEBUFFER (offscreen1);
  g_assert_true (cogl_framebuffer_allocate (fb1, &error));

  texture2 = cogl_texture_2d_new_with_format (cogl_context,
                                              n_colors, 1,
                                              COGL_PIXEL_FORMAT_RGBA_FP_32323232);
  offscreen2 = cogl_offscreen_new_with_texture (texture2);
  fb2 = COGL_FRAMEBUFFER (offscreen2);
  g_assert_true (cogl_framebuffer_allocate (fb2, &error));

  cogl_framebuffer_orthographic (fb1, 0, 0, n_colors, 1, -1, 1);
  cogl_framebuffer_orthographic (fb2, 0, 0, n_colors, 1, -1, 1);
  cogl_framebuffer_clear4f (fb1, COGL_BUFFER_BIT_COLOR, 0.0f, 0.0f, 0.0f, 0.0f);
  cogl_framebuffer_clear4f (fb2, COGL_BUFFER_BIT_COLOR, 0.0f, 0.0f, 0.0f, 0.0f);

  /* Pipeline 1: using cached ClutterColorTransform */
  pipeline1 = cogl_pipeline_new (cogl_context);
  {
    ClutterColorTransform *transform1;
    ClutterColorPipeline *cp;

    transform1 =
      clutter_color_transform_from_color_states (context,
                                                 src_color_state,
                                                 target_color_state,
                                                 CLUTTER_COLOR_STATE_TRANSFORM_OPAQUE);
    cp = clutter_color_transform_get_pipeline (transform1);
    clutter_color_pipeline_shader_add_transform (cp, pipeline1);
  }

  for (int i = 0; i < n_colors; i++)
    {
      CoglColor color;
      cogl_color_init_from_4f (&color,
                               test_colors[i].r,
                               test_colors[i].g,
                               test_colors[i].b,
                               test_colors[i].a);
      cogl_pipeline_set_color (pipeline1, &color);
      cogl_framebuffer_draw_rectangle (fb1, pipeline1, i, 0, i + 1, 1);
    }
  cogl_framebuffer_finish (fb1);

  /* Pipeline 2: using same cached transform */
  pipeline2 = cogl_pipeline_new (cogl_context);
  transform = clutter_color_transform_from_color_states (context,
                                                         src_color_state,
                                                         target_color_state,
                                                         CLUTTER_COLOR_STATE_TRANSFORM_OPAQUE);
  color_pipeline = clutter_color_transform_get_pipeline (transform);

  clutter_color_pipeline_shader_add_transform (color_pipeline,
                                               pipeline2);

  for (int i = 0; i < n_colors; i++)
    {
      CoglColor color;
      cogl_color_init_from_4f (&color,
                               test_colors[i].r,
                               test_colors[i].g,
                               test_colors[i].b,
                               test_colors[i].a);
      cogl_pipeline_set_color (pipeline2, &color);
      cogl_framebuffer_draw_rectangle (fb2, pipeline2, i, 0, i + 1, 1);
    }
  cogl_framebuffer_finish (fb2);

  /* Compare results - use looser epsilon for ICC transforms due to 3D LUT sampling */
  epsilon = (test_case->src_type == COLOR_STATE_TYPE_ICC ||
             test_case->target_type == COLOR_STATE_TYPE_ICC)
            ? COLOR_TRANSFORM_EPSILON_ICC
            : COLOR_TRANSFORM_EPSILON;

  for (int i = 0; i < n_colors; i++)
    {
      float result1[4], result2[4];

      cogl_framebuffer_read_pixels (fb1, i, 0, 1, 1,
                                    COGL_PIXEL_FORMAT_RGBA_FP_32323232_PRE,
                                    (uint8_t *) result1);
      cogl_framebuffer_read_pixels (fb2, i, 0, 1, 1,
                                    COGL_PIXEL_FORMAT_RGBA_FP_32323232_PRE,
                                    (uint8_t *) result2);

      if (!G_APPROX_VALUE (result1[0], result2[0], epsilon) ||
          !G_APPROX_VALUE (result1[1], result2[1], epsilon) ||
          !G_APPROX_VALUE (result1[2], result2[2], epsilon))
        {
          g_autofree char *pipeline_str = NULL;

          pipeline_str = clutter_color_pipeline_to_string (color_pipeline);
          g_test_message ("Shader transform mismatch [%s] pixel %d:\n"
                          "pipeline:        %s\n"
                          "input:           (%.5f, %.5f, %.5f, %.5f)\n"
                          "color_state:     (%.5f, %.5f, %.5f)\n"
                          "color_pipeline:  (%.5f, %.5f, %.5f)\n"
                          "diff:            (%.5f, %.5f, %.5f)\n",
                          test_case->name, i,
                          pipeline_str,
                          test_colors[i].r, test_colors[i].g,
                          test_colors[i].b, test_colors[i].a,
                          result1[0], result1[1], result1[2],
                          result2[0], result2[1], result2[2],
                          ABS (result1[0] - result2[0]),
                          ABS (result1[1] - result2[1]),
                          ABS (result1[2] - result2[2]));
          g_assert_not_reached ();
        }
    }
}

static void
color_pipeline_vs_color_state_shader (void)
{
  for (int i = 0; i < G_N_ELEMENTS (test_cases); i++)
    test_shader_transform (&test_cases[i]);
}

static ClutterColorState *
create_hdr_state_full (gboolean                output,
                       float                   peak,
                       float                   max_cll,
                       float                   reference,
                       const ClutterPrimaries *primaries)
{
  ClutterContext *context = clutter_test_get_context ();
  ClutterColorimetry colorimetry = {
    .type = CLUTTER_COLORIMETRY_TYPE_COLORSPACE,
    .colorspace = CLUTTER_COLORSPACE_BT2020,
  };
  ClutterEOTF eotf = {
    .type = CLUTTER_EOTF_TYPE_NAMED,
    .tf_name = CLUTTER_TRANSFER_FUNCTION_PQ,
  };
  ClutterLuminance lum = {
    .type = CLUTTER_LUMINANCE_TYPE_EXPLICIT,
    .max = 10000.0f,
    .ref = reference,
  };
  ClutterColorMasteringMetadata metadata = {
    .has_luminance = peak > 0.0f,
    .max_lum = peak,
    .has_max_cll = max_cll > 0.0f,
    .max_cll = max_cll,
  };

  if (primaries)
    {
      metadata.has_primaries = TRUE;
      metadata.primaries = *primaries;
    }

  if (output)
    return clutter_color_state_params_new_for_output (context, colorimetry,
                                                       eotf, lum, &metadata, FALSE, 1.0f);
  else
    return clutter_color_state_params_new_with_mastering (context, colorimetry,
                                                           eotf, lum, &metadata);
}

static ClutterColorState *
create_hdr_state (gboolean output,
                  float    peak,
                  float    max_cll,
                  float    reference)
{
  return create_hdr_state_full (output, peak, max_cll, reference, NULL);
}

static ClutterColorPipeline *
get_test_pipeline (ClutterColorState *source,
                   ClutterColorState *target)
{
  ClutterColorTransform *transform;

  transform = clutter_color_transform_from_color_states (
    clutter_test_get_context (), source, target, 0);
  return clutter_color_transform_get_pipeline (transform);
}

/* Absolute PQ values using ST 2084 constants in double precision. */
static float
encode_pq (double nits)
{
  double v = pow (nits / 10000.0, 2610.0 / 16384.0);

  double ratio = (3424.0 + 32.0 * 2413.0 * v) / (4096.0 + 32.0 * 2392.0 * v);

  return (float) pow (ratio, 2523.0 / 32.0);
}

static void
test_hdr_tone_mapping (void)
{
  const float levels[] = { 0, 80, 203, 300, 400, 600, 1000, 2000, 4000, 5000 };
  g_autoptr (ClutterColorState) source = create_hdr_state (FALSE, 4000, 0, 203);
  g_autoptr (ClutterColorState) target = create_hdr_state (TRUE, 600, 0, 203);
  g_autoptr (ClutterColorState) blend = clutter_color_state_get_blending (target, FALSE);
  g_autoptr (ClutterColorState) linear = clutter_color_state_get_blending (target, TRUE);
  ClutterColorPipeline *direct = get_test_pipeline (source, target);
  float last = -1.0f;

  for (int i = 0; i < G_N_ELEMENTS (levels); i++)
    {
      float pq = encode_pq (levels[i]);
      float pixel[] = { pq, pq, pq, 1.0f };
      ClutterColorState *buffers[] = { blend, linear };

      clutter_color_pipeline_do_transform (direct, pixel, 1);
      if (levels[i] <= 300)
        g_assert_cmpfloat_with_epsilon (pixel[0], pq, 0.0002f);
      if (levels[i] <= 4000)
        g_assert_cmpfloat (pixel[0], >, last);
      if (levels[i] >= 4000)
        g_assert_cmpfloat_with_epsilon (pixel[0], encode_pq (600), 0.0002f);
      last = pixel[0];

      /* A surface through either blend buffer must match a single pass. */
      for (int j = 0; j < G_N_ELEMENTS (buffers); j++)
        {
          float via_blend[] = { pq, pq, pq, 1.0f };

          clutter_color_pipeline_do_transform (
            get_test_pipeline (source, buffers[j]), via_blend, 1);
          clutter_color_pipeline_do_transform (
            get_test_pipeline (buffers[j], target), via_blend, 1);
          for (int c = 0; c < 3; c++)
            g_assert_cmpfloat_with_epsilon (via_blend[c], pixel[c], 0.0002f);
        }
    }
}

static void
test_hdr_peak_selection (void)
{
  const struct {
    float source_peak, max_cll, target_peak, target_white, input, expected;
  } cases[] = {
    { 4000, 1000, 600, 203, 1000, 600 },
    { 4000, 400, 600, 203, 400, 400 },
    { 0, 1000, 600, 203, 1000, 600 },
    { 4000, 0, 0, 203, 4000, 4000 },
    { 0, 0, 600, 203, 1000, 1000 },
    { 4000, 0, 600, 101.5f, 203, 101.5f },
    { 4000, 0, 600, 101.5f, 4000, 600 },
    { 1000, 0, 600, 101.5f, 1000, 500 },
  };

  for (int i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (ClutterColorState) source =
        create_hdr_state (FALSE, cases[i].source_peak, cases[i].max_cll, 203);
      g_autoptr (ClutterColorState) target =
        create_hdr_state (TRUE, cases[i].target_peak, 0, cases[i].target_white);
      float pq = encode_pq (cases[i].input);
      float pixel[] = { pq, pq, pq, 1.0f };

      clutter_color_pipeline_do_transform (get_test_pipeline (source, target),
                                           pixel, 1);
      g_assert_cmpfloat_with_epsilon (pixel[0], encode_pq (cases[i].expected),
                                      0.0002f);
    }
}

static void
test_hdr_gamut (void)
{
  /* Reference values in nits from a double precision RGB -> XYZ ->
   * panel calculation, using the D65 xy coordinates of each space. */
  const struct {
    float input[3];
    float srgb[3];
    float p3[3];
  } cases[] = {
    { { 100, 0, 0 }, { 76.2864f, 8.4492f, 8.4492f }, { 85.3219f, 5.2298f, 5.2298f } },
    { { 0, 100, 0 }, { 31.4797f, 85.0493f, 31.4797f }, { 19.9252f, 90.5369f, 19.9252f } },
    { { 0, 0, 100 }, { 3.2691f, 3.2691f, 48.1431f }, { 3.0166f, 3.0166f, 52.1480f } },
    { { 600, 300, 300 }, { 495.4822f, 337.2397f, 337.2397f }, { 529.6904f, 325.0513f, 325.0513f } },
    { { 100, 80, 40 }, { 100, 80, 40 }, { 100, 80, 40 } },
    { { 203, 203, 203 }, { 203, 203, 203 }, { 203, 203, 203 } },
    { { 1000, 1000, 1000 }, { 1000, 1000, 1000 }, { 1000, 1000, 1000 } },
  };
  const ClutterColorspace spaces[] = { CLUTTER_COLORSPACE_SRGB, CLUTTER_COLORSPACE_P3 };
  g_autoptr (ClutterColorState) source = create_hdr_state (FALSE, 0, 0, 203);

  for (int i = 0; i < G_N_ELEMENTS (spaces); i++)
    {
      const ClutterPrimaries *p = clutter_colorspace_to_primaries (spaces[i]);
      g_autoptr (ClutterColorState) target =
        create_hdr_state_full (TRUE, 600, 0, 203, p);
      g_autoptr (ClutterColorState) blend = clutter_color_state_get_blending (target, FALSE);
      g_autoptr (ClutterColorState) linear = clutter_color_state_get_blending (target, TRUE);
      ClutterColorState *buffers[] = { NULL, blend, linear };

      for (int j = 0; j < G_N_ELEMENTS (cases); j++)
        {
          const float *expected = i == 0 ? cases[j].srgb : cases[j].p3;

          for (int k = 0; k < G_N_ELEMENTS (buffers); k++)
            {
              float pixel[4] = { 0, 0, 0, 1 };

              for (int c = 0; c < 3; c++)
                pixel[c] = encode_pq (cases[j].input[c]);

              if (buffers[k])
                clutter_color_pipeline_do_transform (
                  get_test_pipeline (source, buffers[k]), pixel, 1);

              clutter_color_pipeline_do_transform (
                get_test_pipeline (buffers[k] ? buffers[k] : source, target),
                pixel, 1);

              for (int c = 0; c < 3; c++)
                g_assert_cmpfloat_with_epsilon (pixel[c], encode_pq (expected[c]),
                                                0.0003f);
              g_assert_cmpfloat (pixel[3], ==, 1.0f);
            }
        }
    }
}

static void
test_hdr_gamut_fallback (void)
{
  const ClutterPrimaries *p3 = clutter_colorspace_to_primaries (CLUTTER_COLORSPACE_P3);
  ClutterPrimaries invalid[] = { *p3, *p3, *p3, *p3 };
  g_autoptr (ClutterColorState) source = create_hdr_state (FALSE, 0, 0, 203);
  g_autoptr (ClutterColorState) mastering =
    create_hdr_state_full (FALSE, 0, 0, 203, p3);
  g_autoptr (ClutterColorState) panel =
    create_hdr_state_full (TRUE, 0, 0, 203, p3);
  g_autoptr (ClutterColorState) unknown =
    create_hdr_state (TRUE, 600, 0, 203);
  float pq = encode_pq (100);
  float baseline[] = { pq, 0, 0, 1 };
  float pixel[] = { pq, 0, 0, 1 };

  /* Panel gamut is independent of peak metadata. A client's matching
   * mastering primaries must never turn it into a display transform. */
  g_assert_false (clutter_color_state_equals (panel, mastering));
  clutter_color_pipeline_do_transform (get_test_pipeline (source, mastering),
                                       pixel, 1);
  g_assert_cmpfloat_with_epsilon (pixel[0], pq, 0.0002f);
  clutter_color_pipeline_do_transform (get_test_pipeline (source, panel),
                                       pixel, 1);
  g_assert_cmpfloat_with_epsilon (pixel[0], encode_pq (85.3219), 0.0003f);

  /* Compare against the normal PQ round trip, including its rounding
   * near zero, rather than assuming exact cancellation of two matrices. */
  clutter_color_pipeline_do_transform (get_test_pipeline (source, unknown),
                                       baseline, 1);
  invalid[0].w_y = 0.0f;
  invalid[1].r_x = invalid[1].g_x;
  invalid[1].r_y = invalid[1].g_y;
  invalid[2].w_x = 0.01f;
  invalid[3].b_y = NAN;
  for (int i = 0; i < G_N_ELEMENTS (invalid); i++)
    {
      g_autoptr (ClutterColorState) bad =
        create_hdr_state_full (TRUE, 600, 0, 203, &invalid[i]);
      float sample[] = { pq, 0, 0, 1 };

      clutter_color_pipeline_do_transform (get_test_pipeline (source, bad),
                                           sample, 1);
      for (int c = 0; c < 4; c++)
        g_assert_cmpfloat (sample[c], ==, baseline[c]);
    }
}

static void
test_hdr_sdr_capture (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) pq = create_hdr_state (FALSE, 0, 0, 203);
  g_autoptr (ClutterColorState) tagged = create_hdr_state (FALSE, 4000, 0, 203);
  g_autoptr (ClutterColorState) scrgb =
    clutter_color_state_params_new_full (context, CLUTTER_COLORSPACE_SRGB,
                                         CLUTTER_TRANSFER_FUNCTION_LINEAR,
                                         NULL, -1, 0, 80, 203, -1);
  g_autoptr (ClutterColorState) sdr =
    clutter_color_state_params_new (context, CLUTTER_COLORSPACE_SRGB,
                                    CLUTTER_TRANSFER_FUNCTION_GAMMA22);
  g_autoptr (ClutterColorState) capture =
    clutter_color_state_params_new_for_sdr_capture (context);
  g_autoptr (ClutterColorState) linear = clutter_color_state_get_blending (capture, TRUE);
  const float levels[] = { 1, 80, 203, 400, 1000, 4000 };
  const float desktop[][4] = { { 1, 1, 1, 1 }, { 0.6f, 0.3f, 0.2f, 1 } };
  ClutterColorState *sources[] = { pq, scrgb, tagged };
  float ui[G_N_ELEMENTS (desktop)][4];
  float red[] = { encode_pq (400), 0, 0, 1 };

  g_assert_false (clutter_color_state_equals (sdr, capture));
  for (int i = 0; i < G_N_ELEMENTS (sources); i++)
    {
      float last = -1.0f;

      for (int j = 0; j < G_N_ELEMENTS (levels); j++)
        {
          float signal = sources[i] == scrgb ? levels[j] / 80 : encode_pq (levels[j]);
          float sample[] = { signal, signal, signal, 1 };
          float via_linear[] = { signal, signal, signal, 1 };

          clutter_color_pipeline_do_transform (
            get_test_pipeline (sources[i], capture), sample, 1);
          clutter_color_pipeline_do_transform (
            get_test_pipeline (sources[i], linear), via_linear, 1);
          clutter_color_pipeline_do_transform (
            get_test_pipeline (linear, capture), via_linear, 1);
          g_assert_cmpfloat (sample[0], >, last);
          last = sample[0];
          for (int c = 0; c < 3; c++)
            {
              g_assert_cmpfloat (sample[c], <=, 1.0003f);
              g_assert_cmpfloat_with_epsilon (sample[c], via_linear[c], 0.0003f);
              if (levels[j] <= 80)
                g_assert_cmpfloat_with_epsilon (sample[c],
                                                powf (levels[j] / 203, 1.0f / 2.2f),
                                                0.0003f);
            }
        }
      if (sources[i] == tagged)
        g_assert_cmpfloat_with_epsilon (last, 1.0f, 0.0003f);
      else
        g_assert_cmpfloat (last, <, 1.0f);
    }

  /* Colorful HDR is fitted to the recording gamut. SDR desktop levels
   * are unchanged, including full white. */
  clutter_color_pipeline_do_transform (get_test_pipeline (pq, capture), red, 1);
  g_assert_cmpfloat (red[0], >, red[1]);
  for (int c = 0; c < 3; c++)
    {
      g_assert_cmpfloat (red[c], >=, -0.001f);
      g_assert_cmpfloat (red[c], <=, 1.001f);
    }
  memcpy (ui, desktop, sizeof (ui));
  clutter_color_pipeline_do_transform (get_test_pipeline (sdr, capture),
                                       ui[0], G_N_ELEMENTS (ui));
  for (int i = 0; i < G_N_ELEMENTS (ui); i++)
    for (int c = 0; c < 4; c++)
      g_assert_cmpfloat_with_epsilon (ui[i][c], desktop[i][c], 0.0003f);
}

static void
test_hdr_white_point (void)
{
  const float scales[] = { 0.9f, 0.7f, 0.4f };
  const float levels[] = { 1, 80, 203, 600 };
  g_autoptr (ClutterColorState) source = create_hdr_state (FALSE, 0, 0, 203);
  g_autoptr (ClutterColorState) output = create_hdr_state (TRUE, 600, 0, 203);
  g_autoptr (ClutterColorState) warm =
    clutter_color_state_params_with_output_scales (
      CLUTTER_COLOR_STATE_PARAMS (output), scales);

  g_assert_false (clutter_color_state_equals (warm, output));
  for (int i = 0; i < 2; i++)
    {
      g_autoptr (ClutterColorState) blend = clutter_color_state_get_blending (output, i);
      g_autoptr (ClutterColorState) warm_blend = clutter_color_state_get_blending (warm, i);

      g_assert_true (clutter_color_state_equals (blend, warm_blend));
      for (int j = 0; j < G_N_ELEMENTS (levels); j++)
        {
          float pq = encode_pq (levels[j]);
          float sample[] = { pq, pq, pq, 1 };

          clutter_color_pipeline_do_transform (
            get_test_pipeline (source, warm_blend), sample, 1);
          clutter_color_pipeline_do_transform (
            get_test_pipeline (warm_blend, warm), sample, 1);

          for (int c = 0; c < 3; c++)
            g_assert_cmpfloat_with_epsilon (sample[c], encode_pq (levels[j] * scales[c]),
                                            0.0003f);
        }
    }
}

static void
check_shader_pixels (ClutterColorState *source,
                     ClutterColorState *target,
                     const float        input[][4],
                     float              result[][4],
                     int                width)
{
  CoglContext *ctx = clutter_backend_get_cogl_context (clutter_test_get_backend ());
  const CoglPixelFormat format = COGL_PIXEL_FORMAT_RGBA_FP_32323232_PRE;
  ClutterColorPipeline *cp = get_test_pipeline (source, target);
  g_autoptr (CoglPipeline) pipeline = cogl_pipeline_new (ctx);
  g_autofree float *cpu = g_memdup2 (input, width * sizeof (input[0]));
  g_autoptr (CoglTexture) src = NULL;
  g_autoptr (CoglTexture) dst = NULL;
  g_autoptr (CoglOffscreen) offscreen = NULL;
  g_autoptr (GError) error = NULL;
  CoglFramebuffer *fb;

  src = cogl_texture_2d_new_from_data (ctx, width, 1, format, 0,
                                       (const uint8_t *) input, &error);
  g_assert_no_error (error);
  dst = cogl_texture_2d_new_with_format (ctx, width, 1, format);
  offscreen = cogl_offscreen_new_with_texture (dst);
  fb = COGL_FRAMEBUFFER (offscreen);
  g_assert_true (cogl_framebuffer_allocate (fb, &error));
  cogl_framebuffer_orthographic (fb, 0, 0, width, 1, -1, 1);

  clutter_color_pipeline_do_transform (cp, cpu, width);
  cogl_pipeline_set_layer_texture (pipeline, 0, src);
  cogl_pipeline_set_blend (pipeline, "RGBA=ADD(SRC_COLOR, 0)", NULL);
  clutter_color_pipeline_shader_add_transform (cp, pipeline);
  cogl_framebuffer_draw_rectangle (fb, pipeline, 0, 0, width, 1);
  cogl_framebuffer_read_pixels (fb, 0, 0, width, 1, format, (uint8_t *) result);

  for (int j = 0; j < width; j++)
    for (int c = 0; c < 4; c++)
      g_assert_cmpfloat_with_epsilon (result[j][c], cpu[4 * j + c], 0.0003f);
}

static void
test_hdr_shader (void)
{
  const float warm[] = { 0.9f, 0.7f, 0.4f };
  const struct {
    float peak;
    const ClutterPrimaries *panel;
    const float *scales;
    float expected_red;
  } cases[] = {
    { 600, NULL, NULL, 600 },
    { 1000, NULL, NULL, 1000 },
    { 610, NULL, NULL, 610 },
    { 600, clutter_colorspace_to_primaries (CLUTTER_COLORSPACE_SRGB), NULL, 440.2088f },
    { 600, clutter_colorspace_to_primaries (CLUTTER_COLORSPACE_P3), NULL, 491.4338f },
    { 600, NULL, warm, 540 },
  };
  const float input[][4] = {
    { 0, 0, 0, 0 },
    { encode_pq (203), encode_pq (203), encode_pq (203), 1 },
    { encode_pq (4000), encode_pq (1000), encode_pq (400), 1 },
    { encode_pq (4000) / 2, encode_pq (1000) / 2, encode_pq (400) / 2, 0.5f },
  };
  int width = G_N_ELEMENTS (input);
  g_autoptr (ClutterColorState) source = create_hdr_state (FALSE, 4000, 0, 203);

  for (int i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (ClutterColorState) output =
        create_hdr_state_full (TRUE, cases[i].peak, 0, 203, cases[i].panel);
      g_autoptr (ClutterColorState) target = cases[i].scales ?
        clutter_color_state_params_with_output_scales (CLUTTER_COLOR_STATE_PARAMS (output),
                                                       cases[i].scales) :
        g_object_ref (output);
      float result[G_N_ELEMENTS (input)][4];

      check_shader_pixels (source, target, input, result, width);
      g_assert_cmpfloat_with_epsilon (result[2][0], encode_pq (cases[i].expected_red),
                                      0.0003f);
      if (!cases[i].panel)
        {
          float green = cases[i].peak / 4;
          float blue = cases[i].peak / 10;

          if (cases[i].scales)
            {
              green *= cases[i].scales[1];
              blue *= cases[i].scales[2];
            }
          g_assert_cmpfloat_with_epsilon (result[2][1], encode_pq (green), 0.0003f);
          g_assert_cmpfloat_with_epsilon (result[2][2], encode_pq (blue), 0.0003f);
        }
      g_assert_cmpfloat (result[3][3], ==, 0.5f);
      for (int c = 0; c < 3; c++)
        g_assert_cmpfloat_with_epsilon (result[3][c] * 2, result[2][c], 0.0003f);
    }
}

static void
test_hlg_reference (void)
{
  ClutterContext *context = clutter_test_get_context ();
  const ClutterCicp cicp = {
    .primaries = CLUTTER_CICP_PRIMARIES_BT2020,
    .transfer = CLUTTER_CICP_TRANSFER_HLG,
    .video_full_range_flag = 1,
  };
  g_autoptr (GError) error = NULL;
  g_autoptr (ClutterColorState) hlg =
    clutter_color_state_params_new_from_cicp (context, &cicp, &error);
  g_autoptr (ClutterColorState) pq = create_hdr_state (TRUE, 1000, 0, 203);
  const float input[][4] = {
    { 0, 0, 0, 0 },
    { 0, 0, 0, 1 },
    { 0.25f, 0.25f, 0.25f, 1 },
    { 0.5f, 0.5f, 0.5f, 1 },
    { 0.75f, 0.75f, 0.75f, 1 },
    { 1, 1, 1, 1 },
    { 0.75f, 0.5f, 0.25f, 1 },
    { 0.375f, 0.25f, 0.125f, 0.5f },
  };
  /* BT.2100-2 Table 5 at 1000 cd/m² with zero black lift. The last
   * two samples use one shared scene luminance across RGB. */
  const double neutral[] = { 0, 0, 9.605291, 50.697028, 203.152145, 1000 };
  const double mixed[] = { 175.460037, 55.183909, 13.795977 };
  float encoded[G_N_ELEMENTS (input)][4];
  float decoded[G_N_ELEMENTS (input)][4];

  g_assert_no_error (error);
  g_assert_cmpint (clutter_color_state_required_format (hlg), ==,
                   CLUTTER_ENCODING_REQUIRED_FORMAT_UINT10);
  check_shader_pixels (hlg, pq, input, encoded, G_N_ELEMENTS (input));
  for (int i = 0; i < G_N_ELEMENTS (input); i++)
    {
      g_assert_cmpfloat (encoded[i][3], ==, input[i][3]);
      for (int c = 0; c < 3; c++)
        {
          double nits = i < G_N_ELEMENTS (neutral) ? neutral[i] : mixed[c];

          g_assert_cmpfloat_with_epsilon (encoded[i][c],
                                          encode_pq (nits) * input[i][3],
                                          0.0003f);
        }
    }

  check_shader_pixels (pq, hlg, encoded, decoded, G_N_ELEMENTS (input));
  for (int i = 0; i < G_N_ELEMENTS (input); i++)
    for (int c = 0; c < 4; c++)
      g_assert_cmpfloat_with_epsilon (decoded[i][c], input[i][c], 0.0003f);
}

static void
test_hlg_destinations (void)
{
  ClutterContext *context = clutter_test_get_context ();
  g_autoptr (ClutterColorState) hlg =
    clutter_color_state_params_new (context, CLUTTER_COLORSPACE_BT2020,
                                    CLUTTER_TRANSFER_FUNCTION_HLG);
  g_autoptr (ClutterColorState) low = create_hdr_state (TRUE, 600, 0, 203);
  g_autoptr (ClutterColorState) high = create_hdr_state (TRUE, 1200, 0, 203);
  g_autoptr (ClutterColorState) unknown = create_hdr_state (TRUE, 0, 0, 203);
  g_autoptr (ClutterColorState) sdr =
    clutter_color_state_params_new (context, CLUTTER_COLORSPACE_SRGB,
                                    CLUTTER_TRANSFER_FUNCTION_GAMMA22);
  g_autoptr (ClutterColorState) stream =
    clutter_color_state_params_new_for_sdr_capture (context);
  ClutterColorState *targets[] = { low, high, unknown, sdr, stream };
  const float peaks[] = { encode_pq (600), encode_pq (1000),
                          encode_pq (1000), 1.0f, 1.0f };
  float ramp[1024][4];
  float direct[1024][4];
  float blended[1024][4];

  for (int i = 0; i < G_N_ELEMENTS (ramp); i++)
    {
      float x = i / 1023.0f;

      ramp[i][0] = ramp[i][1] = ramp[i][2] = x;
      ramp[i][3] = 1.0f;
    }

  for (int t = 0; t < G_N_ELEMENTS (targets); t++)
    {
      ClutterColorState *target = targets[t];

      check_shader_pixels (hlg, target, ramp, direct, G_N_ELEMENTS (ramp));
      g_assert_cmpfloat_with_epsilon (direct[0][0], 0.0f, 0.0001f);
      g_assert_cmpfloat_with_epsilon (direct[1023][0], peaks[t], 0.0003f);
      for (int i = 1; i < G_N_ELEMENTS (ramp); i++)
        g_assert_cmpfloat (direct[i][0], >, direct[i - 1][0]);

      for (int linear = 0; linear <= 1; linear++)
        {
          g_autoptr (ClutterColorState) blend =
            clutter_color_state_get_blending (target, linear);

          memcpy (blended, ramp, sizeof (ramp));
          clutter_color_pipeline_do_transform (
            get_test_pipeline (hlg, blend), blended[0], G_N_ELEMENTS (ramp));
          clutter_color_pipeline_do_transform (
            get_test_pipeline (blend, target), blended[0], G_N_ELEMENTS (ramp));
          for (int i = 0; i < G_N_ELEMENTS (ramp); i++)
            for (int c = 0; c < 4; c++)
              g_assert_cmpfloat_with_epsilon (blended[i][c], direct[i][c], 0.0003f);
        }
    }
}

static void
test_hdr_output_profile (void)
{
  const float neutral[] = { 1, 1, 1 };
  const float xyz[] = { 1, 0.05f, 0, 0, 1, 0, 0, 0, 1 };
  const float curves[] = { 0, 0.375f, 0.75f, 0, 0.5f, 1, 0, 0.25f, 1 };
  g_autoptr (GBytes) lut = g_bytes_new (curves, sizeof (curves));
  g_autoptr (ClutterColorState) source = create_hdr_state (FALSE, 0, 0, 203);
  g_autoptr (ClutterColorState) output = create_hdr_state (TRUE, 600, 0, 203);
  ClutterColorStateParams *params = CLUTTER_COLOR_STATE_PARAMS (output);
  g_autoptr (ClutterColorState) calibrated =
    clutter_color_state_params_with_output_calibration (params, neutral, xyz, lut);
  g_autoptr (ClutterColorState) matrix_only =
    clutter_color_state_params_with_output_calibration (params, neutral, xyz, NULL);
  g_autoptr (ClutterColorState) lut_only =
    clutter_color_state_params_with_output_calibration (params, neutral, NULL, lut);
  float q = encode_pq (100);
  const float input[][4] = {
    { 0, 0, 0, 0 },
    { q, q, q, 1 },
    { q / 2, q / 2, q / 2, 0.5f },
  };
  /* X' = X + 0.05 Y. The first column of XYZ to BT.2020 gives
   * the RGB delta for a neutral 100 cd/m² patch. */
  const float expected[] = {
    0.75f * encode_pq (100 + 5 * 1.71665),
    encode_pq (100 - 5 * 0.66668),
    1.5f * encode_pq (100 + 5 * 0.01764) - 0.5f,
  };
  float result[G_N_ELEMENTS (input)][4];

  g_assert_false (clutter_color_state_equals (matrix_only, calibrated));
  g_assert_false (clutter_color_state_equals (lut_only, calibrated));
  g_assert_true (clutter_color_pipeline_shader_needs_color_state (source, lut_only, 0));
  g_assert_true (clutter_color_pipeline_shader_needs_color_state (source, matrix_only, 0));

  check_shader_pixels (source, calibrated, input, result, G_N_ELEMENTS (input));
  for (int i = 0; i < G_N_ELEMENTS (input); i++)
    {
      g_assert_cmpfloat (result[i][3], ==, input[i][3]);
      for (int c = 0; c < 3; c++)
        g_assert_cmpfloat_with_epsilon (result[i][c], expected[c] * input[i][3],
                                        0.0003f);
    }

  for (int linear = 0; linear <= 1; linear++)
    {
      g_autoptr (ClutterColorState) blend =
        clutter_color_state_get_blending (calibrated, linear);
      g_autoptr (ClutterColorState) original =
        clutter_color_state_get_blending (output, linear);
      float pixels[G_N_ELEMENTS (input)][4];

      g_assert_true (clutter_color_state_equals (blend, original));
      check_shader_pixels (source, blend, input, pixels, G_N_ELEMENTS (input));
      check_shader_pixels (blend, calibrated, pixels, result, G_N_ELEMENTS (input));
      for (int c = 0; c < 3; c++)
        g_assert_cmpfloat_with_epsilon (result[1][c], expected[c], 0.0003f);
    }

  check_shader_pixels (source, lut_only, input, result, G_N_ELEMENTS (input));
  g_assert_cmpfloat_with_epsilon (result[1][0], 0.75f * q, 0.0003f);
  g_assert_cmpfloat_with_epsilon (result[1][1], q, 0.0003f);
  g_assert_cmpfloat_with_epsilon (result[1][2], 1.5f * q - 0.5f, 0.0003f);
}

static void
test_hdr_rendering_preferences (void)
{
  ClutterContext *context = clutter_test_get_context ();
  ClutterColorimetry bt2020 = {
    .type = CLUTTER_COLORIMETRY_TYPE_COLORSPACE,
    .colorspace = CLUTTER_COLORSPACE_BT2020,
  };
  ClutterEOTF pq = {
    .type = CLUTTER_EOTF_TYPE_NAMED,
    .tf_name = CLUTTER_TRANSFER_FUNCTION_PQ,
  };
  ClutterLuminance lum = *clutter_eotf_get_default_luminance (pq);
  ClutterColorMasteringMetadata metadata = { .has_luminance = TRUE, .max_lum = 600 };
  g_autoptr (ClutterColorState) scrgb = clutter_color_state_params_new_for_windows (context, TRUE);
  g_autoptr (ClutterColorState) winpq = clutter_color_state_params_new_for_windows (context, FALSE);
  g_autoptr (ClutterColorState) video = create_hdr_state (FALSE, 0, 0, 203);
  g_autoptr (ClutterColorState) sdr =
    clutter_color_state_params_new (context, CLUTTER_COLORSPACE_SRGB,
                                    CLUTTER_TRANSFER_FUNCTION_GAMMA22);
  g_autoptr (ClutterColorState) target = NULL;
  g_autoptr (ClutterColorState) normal = NULL;
  ClutterColorState *sources[] = { scrgb, winpq, video, sdr };
  float q = encode_pq (400);
  const float input[][4] = {
    { 5, 5, 5, 1 }, { q, q, q, 1 }, { q, q, q, 1 }, { 1, 0, 0, 1 },
  };
  const float expected[] = {
    encode_pq (400), encode_pq (400), encode_pq (400.0 * 120 / 203), encode_pq (120 * 0.2126),
  };

  lum.ref = 120;
  target = clutter_color_state_params_new_for_output (context, bt2020, pq, lum, &metadata, TRUE, 0);
  normal = clutter_color_state_params_new_for_output (context, bt2020, pq, lum, &metadata, FALSE, 1);
  g_assert_false (clutter_color_state_equals (target, normal));

  for (int i = 0; i < G_N_ELEMENTS (input); i++)
    {
      float result[1][4];

      check_shader_pixels (sources[i], target, &input[i], result, 1);
      for (int c = 0; c < 3; c++)
        g_assert_cmpfloat_with_epsilon (result[0][c], expected[i], 0.0004f);

      for (int linear = 0; linear <= 1; linear++)
        {
          g_autoptr (ClutterColorState) blend =
            clutter_color_state_get_blending (target, linear);
          float tmp[1][4];

          check_shader_pixels (sources[i], blend, &input[i], tmp, 1);
          check_shader_pixels (blend, target, tmp, result, 1);
          for (int c = 0; c < 3; c++)
            g_assert_cmpfloat_with_epsilon (result[0][c], expected[i], 0.0004f);
        }
    }

  /* Automatic mode follows reference white. Preserve negative scRGB
   * components until the BT.2020 transform has brought them in gamut. */
  {
    float result[1][4];
    const float wide[][4] = { { -0.1f, 0.8f, 0.25f, 1 } };

    check_shader_pixels (scrgb, normal, input, result, 1);
    g_assert_cmpfloat_with_epsilon (result[0][0], expected[2], 0.0003f);
    check_shader_pixels (scrgb, target, wide, result, 1);
    g_assert_cmpfloat_with_epsilon (result[0][0],
                                    encode_pq (80 * (-0.1 * 0.627404 +
                                                     0.8 * 0.329283 +
                                                     0.25 * 0.043313)), 0.0004f);
  }
}

CLUTTER_TEST_SUITE (
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-rendering", test_hdr_rendering_preferences)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-output-profile", test_hdr_output_profile)
  CLUTTER_TEST_UNIT ("/color-state-transform/hlg-reference", test_hlg_reference)
  CLUTTER_TEST_UNIT ("/color-state-transform/hlg-destinations", test_hlg_destinations)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-sdr-capture", test_hdr_sdr_capture)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-white-point", test_hdr_white_point)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-gamut", test_hdr_gamut)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-gamut-fallback", test_hdr_gamut_fallback)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-tone-mapping", test_hdr_tone_mapping)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-peak-selection", test_hdr_peak_selection)
  CLUTTER_TEST_UNIT ("/color-state-transform/hdr-shader", test_hdr_shader)
  CLUTTER_TEST_UNIT ("/color-state-transform/pipeline-vs-state-cpu", color_pipeline_vs_color_state_cpu)
  CLUTTER_TEST_UNIT ("/color-state-transform/pipeline-vs-state-shader", color_pipeline_vs_color_state_shader)
  CLUTTER_TEST_UNIT ("/color-state-transform/icc-to-params", color_state_transform_icc_to_params)
  CLUTTER_TEST_UNIT ("/color-state-transform/params-to-icc", color_state_transform_params_to_icc)
  CLUTTER_TEST_UNIT ("/color-state-transform/icc-to-icc", color_state_transform_icc_to_icc)
  CLUTTER_TEST_UNIT ("/color-state-transform/params-to-params", color_state_transform_params_to_params)
  CLUTTER_TEST_UNIT ("/color-state-transform/bt2020-to-bt2020", color_state_transform_bt2020_to_bt2020)
)
