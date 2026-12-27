#include "character_internal.h"

static fw_model_instance_t studio(const App *g)
{
   return (fw_model_instance_t){.scale = 1, .yaw = PI + g->previewAngle * PI / 180};
}

static fw_pose_t *preview_pose(void *user, fw_alloc_t *frame, V position)
{
   const App *g = user;
   const CharacterRig *a = g->actors + g->inspected;
   const fw_editor_animation_t *edit = &g->preview;
   fw_clip_sample_t sample = {a->clip[Idle], g->sim->time, 1, true};
   if (edit->active)
      sample = (fw_clip_sample_t){fw_rig_clip_at(a->rig, edit->clip), edit->time, 1, false};
   fw_layers_t *layers = fw_layers_sample(a->motion, &sample, 1, frame);
   if (!edit->base)
      for (int i = PistolAim; i <= LongReload; i++)
         if (sample.clip == a->clip[i])
         {
            enum Clip grip = i < AutoAim ? Grip : i < LongAim ? AutoGrip : LongGrip;
            fw_layers_override(layers, character_phase(a, grip, 1, 1), a->fingers);
         }
   fw_model_instance_t model = studio(g);
   model.position = position;
   return fw_layers_evaluate(layers, model, frame);
}

fw_editor_ragdoll_desc_t character_preview(App *g, fw_alloc_t *frame)
{
   const CharacterRig *a = g->actors + g->inspected;
   return (fw_editor_ragdoll_desc_t){.rig = a->rig, .frame = frame, .physics = character_physics(),
       .sample = preview_pose, .user = g, .path = a->source_path,
       .name = g->inspected < AVATARS ? faces[g->inspected] : "Robot"};
}

void inspect_character(Models *m)
{
   App *g = m->g;
   fw_model_instance_t body = studio(g);
   fw_pose_t *pose = NULL;
   if (g->preview.active)
      pose = fw_editor_ragdoll_scene(g->preview.physics ? g->studio : NULL, m->scene, m->frame, &body);
   if (!pose)
      pose = preview_pose(g, m->frame, ZERO);
   if (pose)
      submit_character(m, g->inspected, body, pose);
}

bool select_character(fw_game_t *game, const fw_scene_hit_t *hit)
{
   App *g = game->state;
   const CharacterRig *a = g->actors + g->inspected;
   if (hit->kind != FW_SCENE_SKIN || hit->skin != a->pick)
      return false;
   if (g->preview.physics)
      fw_editor_ragdoll_select(g->studio, a->physics, &hit->surface);
   return true;
}

bool character_dirty(const fw_game_t *game)
{
   const App *g = game->state;
   for (int i = 0; i < g->charactersReady && i < ACTORS; ++i)
      if (g->actors[i].source_path && fw_editor_ragdoll_dirty(g->actors[i].draft))
         return true;
   return false;
}

void close_studio(App *g)
{
   fw_editor_ragdoll_close(g->studio);
   g->studio = NULL;
}

void character_tool(fw_game_t *game, fw_editor_tool_t *tool)
{
   App *g = game->state;
   CharacterRig *a = g->actors + g->inspected;
   if (g->studio != a->draft)
      close_studio(g);
   if (!a->draft && a->physics)
   {
      a->draft = fw_alloc_push_struct(game->engine, fw_editor_ragdoll_state_t);
      fw_editor_ragdoll_init(a->draft, &a->definition);
   }
   g->studio = a->draft;
   g->preview.physics_available = g->studio != NULL;
   bool draw = fw_editor_animation(tool, a->rig, &g->preview);
   fw_editor_ragdoll_desc_t desc = character_preview(g, game->frame);
   if (g->studio)
      fw_editor_ragdoll_inspect(tool, &g->preview, g->studio, &desc);
   if (!draw || g->preview.physics)
      return;

   fw_editor_skeleton(tool, preview_pose(g, game->frame, ZERO), a->upper, NULL, 0);
   char label[64];
   snprintf(label, sizeof label, "Next model  (%d/%d)", g->inspected + 1, ACTORS);
   bool next = fw_editor_button(tool, label);
   bool prev = fw_editor_button(tool, "Previous model");
   if (next || prev)
   {
      g->inspected = (g->inspected + (next ? 1 : ACTORS - 1)) % ACTORS;
      return;
   }
   snprintf(label, sizeof label, "%s    /    %u joints", desc.name, fw_rig_joint_count(a->rig));
   fw_editor_note(tool, label);
   fw_editor_slider(tool, "Turn (deg)", &g->previewAngle, -180, 180);
   if (fw_editor_button(tool, "Face camera"))
      g->previewAngle = 0;
}
