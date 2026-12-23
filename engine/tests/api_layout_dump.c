/* Prints the binary layout of vf_api.h: struct sizes/alignments, field offsets and constant values.
 * `cargo xtask check-api` compares this output with rust/vf-sys (vf_sys::layout::dump()).
 * Keep the lists complete: every struct, field and #define of vf_api.h belongs here. */
#include "vf/vf_api.h"

#include <stdalign.h>
#include <stdio.h>

#define S(T)    printf("S %s %u %u\n", #T, (unsigned)sizeof(T), (unsigned)alignof(T))
#define F(T, f) printf("F %s.%s %u\n", #T, #f, (unsigned)offsetof(T, f))
#define K(name) printf("K %s %llu\n", #name, (unsigned long long)(name))

int main(void) {
    S(VfStr);
    F(VfStr, ptr);
    F(VfStr, len);
    S(VfIVec3);
    F(VfIVec3, x);
    F(VfIVec3, y);
    F(VfIVec3, z);
    S(VfVec3);
    F(VfVec3, x);
    F(VfVec3, y);
    F(VfVec3, z);
    S(VfDVec3);
    F(VfDVec3, x);
    F(VfDVec3, y);
    F(VfDVec3, z);
    S(VfIBox);
    F(VfIBox, min);
    F(VfIBox, max);

    S(VfFieldDesc);
    F(VfFieldDesc, name);
    F(VfFieldDesc, type);
    F(VfFieldDesc, offset);
    F(VfFieldDesc, array_len);
    F(VfFieldDesc, flags);
    F(VfFieldDesc, doc);
    F(VfFieldDesc, registry_name);
    F(VfFieldDesc, renamed_from);
    F(VfFieldDesc, nested);
    F(VfFieldDesc, default_value);

    S(VfTypeDesc);
    F(VfTypeDesc, struct_size);
    F(VfTypeDesc, name);
    F(VfTypeDesc, version);
    F(VfTypeDesc, size);
    F(VfTypeDesc, align);
    F(VfTypeDesc, flags);
    F(VfTypeDesc, fields);
    F(VfTypeDesc, field_count);
    F(VfTypeDesc, doc);

    S(VfTermDesc);
    F(VfTermDesc, component);
    F(VfTermDesc, access);
    S(VfResourceAccess);
    F(VfResourceAccess, resource);
    F(VfResourceAccess, access);

    S(VfIter);
    F(VfIter, count);
    F(VfIter, column_count);
    F(VfIter, entities);
    F(VfIter, columns);
    F(VfIter, tick);
    F(VfIter, dt);
    F(VfIter, lod);

    S(VfSystemDesc);
    F(VfSystemDesc, struct_size);
    F(VfSystemDesc, name);
    F(VfSystemDesc, phase);
    F(VfSystemDesc, terms);
    F(VfSystemDesc, term_count);
    F(VfSystemDesc, resources);
    F(VfSystemDesc, resource_count);
    F(VfSystemDesc, every_n_ticks);
    F(VfSystemDesc, flags);
    F(VfSystemDesc, run_after);
    F(VfSystemDesc, run_after_count);
    F(VfSystemDesc, run_before);
    F(VfSystemDesc, run_before_count);
    F(VfSystemDesc, mode);
    F(VfSystemDesc, grain);
    F(VfSystemDesc, fn);
    F(VfSystemDesc, user);

    S(VfCommandDesc);
    F(VfCommandDesc, struct_size);
    F(VfCommandDesc, name);
    F(VfCommandDesc, kind);
    F(VfCommandDesc, flags);
    F(VfCommandDesc, cost_hint);
    F(VfCommandDesc, doc);
    F(VfCommandDesc, example_json);
    F(VfCommandDesc, args_type);
    F(VfCommandDesc, result_schema_json);
    F(VfCommandDesc, validate);
    F(VfCommandDesc, apply);
    F(VfCommandDesc, user);

    S(VfChannelDesc);
    F(VfChannelDesc, struct_size);
    F(VfChannelDesc, name);
    F(VfChannelDesc, element_bits);
    F(VfChannelDesc, storage);
    F(VfChannelDesc, persistence);
    F(VfChannelDesc, default_value);
    F(VfChannelDesc, flags);
    F(VfChannelDesc, doc);

    S(VfVoxelEdit);
    F(VfVoxelEdit, pos);
    F(VfVoxelEdit, channel);
    F(VfVoxelEdit, value);
    S(VfVoxelChange);
    F(VfVoxelChange, pos);
    F(VfVoxelChange, channel);
    F(VfVoxelChange, old_value);
    F(VfVoxelChange, new_value);

    S(VfVoxelSubscriptionDesc);
    F(VfVoxelSubscriptionDesc, struct_size);
    F(VfVoxelSubscriptionDesc, name);
    F(VfVoxelSubscriptionDesc, channels);
    F(VfVoxelSubscriptionDesc, channel_count);
    F(VfVoxelSubscriptionDesc, phase);
    F(VfVoxelSubscriptionDesc, fn);
    F(VfVoxelSubscriptionDesc, user);

    S(VfEngineApi);
    F(VfEngineApi, struct_size);
    F(VfEngineApi, abi_major);
    F(VfEngineApi, abi_minor);
    F(VfEngineApi, last_error);
    F(VfEngineApi, log);
    F(VfEngineApi, profile_begin);
    F(VfEngineApi, profile_end);
    F(VfEngineApi, profile_plot);
    F(VfEngineApi, mem_alloc);
    F(VfEngineApi, mem_free);
    F(VfEngineApi, frame_alloc);
    F(VfEngineApi, string_intern);
    F(VfEngineApi, string_get);
    F(VfEngineApi, component_register);
    F(VfEngineApi, resource_register);
    F(VfEngineApi, phase_register);
    F(VfEngineApi, system_register);
    F(VfEngineApi, command_register);
    F(VfEngineApi, channel_register);
    F(VfEngineApi, voxel_subscribe);
    F(VfEngineApi, content_schema_register);
    F(VfEngineApi, voxel_state_lookup);
    F(VfEngineApi, registry_lookup);
    F(VfEngineApi, ctx_world);
    F(VfEngineApi, ctx_rng_u64);
    F(VfEngineApi, resource_get);
    F(VfEngineApi, entities_spawn);
    F(VfEngineApi, entities_destroy);
    F(VfEngineApi, components_set);
    F(VfEngineApi, components_remove);
    F(VfEngineApi, components_get);
    F(VfEngineApi, voxels_read_box);
    F(VfEngineApi, voxels_read_points);
    F(VfEngineApi, voxels_edit);
    F(VfEngineApi, voxels_fill_box);
    F(VfEngineApi, voxels_raycast);
    F(VfEngineApi, command_submit);
    F(VfEngineApi, command_submit_json);
    F(VfEngineApi, cmd_ctx_world);
    F(VfEngineApi, cmd_ctx_as_system);
    F(VfEngineApi, json_begin_object);
    F(VfEngineApi, json_end_object);
    F(VfEngineApi, json_begin_array);
    F(VfEngineApi, json_end_array);
    F(VfEngineApi, json_key);
    F(VfEngineApi, json_string);
    F(VfEngineApi, json_i64);
    F(VfEngineApi, json_f64);
    F(VfEngineApi, json_bool);
    F(VfEngineApi, json_null);
    F(VfEngineApi, json_component);
    F(VfEngineApi, job_spawn);
    F(VfEngineApi, job_wait);
    F(VfEngineApi, parallel_for);
    F(VfEngineApi, mode_register);
    F(VfEngineApi, resource_find);
    F(VfEngineApi, error_set);
    F(VfEngineApi, component_find);
    F(VfEngineApi, event_register);
    F(VfEngineApi, event_find);
    F(VfEngineApi, events_send);
    F(VfEngineApi, events_read);
    F(VfEngineApi, entities_near);
    F(VfEngineApi, entities_by_number);
    F(VfEngineApi, rays_cast);
    F(VfEngineApi, mode_define);
    F(VfEngineApi, action_register);
    F(VfEngineApi, input_read);

    S(VfSimTime);
    F(VfSimTime, tick);
    F(VfSimTime, dt);
    F(VfSimTime, speed);
    F(VfSimTime, paused);
    F(VfSimTime, tick_rate);

    S(VfTransform);
    F(VfTransform, pos);
    F(VfTransform, rot);
    F(VfTransform, scale);

    S(VfVelocity);
    F(VfVelocity, linear);
    F(VfVelocity, turn);

    S(VfModelRef);
    F(VfModelRef, model);

    S(VfAnim);
    F(VfAnim, clip);
    F(VfAnim, speed);
    F(VfAnim, fade);
    F(VfAnim, restart);
    F(VfAnim, playing);
    F(VfAnim, time);
    F(VfAnim, from);
    F(VfAnim, from_time);
    F(VfAnim, blend);
    F(VfAnim, finished);

    S(VfAttach);
    F(VfAttach, to);
    F(VfAttach, bone);
    F(VfAttach, offset);
    F(VfAttach, rot);
    F(VfAttach, scale);

    S(VfPersistent);
    F(VfPersistent, number);

    S(VfClipEvent);
    F(VfClipEvent, who);
    F(VfClipEvent, name);
    F(VfClipEvent, clip);

    S(VfNearQuery);
    F(VfNearQuery, center);
    F(VfNearQuery, radius);
    F(VfNearQuery, max);

    S(VfNearHit);
    F(VfNearHit, entity);
    F(VfNearHit, distance);
    F(VfNearHit, pad);

    S(VfBody);
    F(VfBody, width);
    F(VfBody, height);
    F(VfBody, step);
    F(VfBody, gravity);
    F(VfBody, climb);
    F(VfBody, flags);
    F(VfBody, landed);

    S(VfLook);
    F(VfLook, yaw);
    F(VfLook, pitch);
    F(VfLook, eye);
    S(VfViewModel);
    F(VfViewModel, of);

    S(VfRayQuery);
    F(VfRayQuery, origin);
    F(VfRayQuery, dir);
    F(VfRayQuery, max);
    F(VfRayQuery, ignore);
    F(VfRayQuery, flags);
    F(VfRayQuery, pad);

    S(VfRayHit);
    F(VfRayHit, entity);
    F(VfRayHit, voxel);
    F(VfRayHit, state);
    F(VfRayHit, kind);
    F(VfRayHit, face);
    F(VfRayHit, distance);
    F(VfRayHit, pad);

    S(VfActionDesc);
    F(VfActionDesc, struct_size);
    F(VfActionDesc, name);
    F(VfActionDesc, kind);
    F(VfActionDesc, keys);
    F(VfActionDesc, key_count);
    F(VfActionDesc, modes);
    F(VfActionDesc, mode_count);
    F(VfActionDesc, command);
    F(VfActionDesc, command_args_json);
    F(VfActionDesc, doc);

    S(VfActionState);
    F(VfActionState, name);
    F(VfActionState, x);
    F(VfActionState, y);
    F(VfActionState, flags);
    F(VfActionState, pad);

    S(VfModeDesc);
    F(VfModeDesc, struct_size);
    F(VfModeDesc, name);
    F(VfModeDesc, flags);
    F(VfModeDesc, doc);

    S(VfGameApi);
    F(VfGameApi, struct_size);
    F(VfGameApi, abi_major);
    F(VfGameApi, abi_minor);
    F(VfGameApi, name);
    F(VfGameApi, version);
    F(VfGameApi, init);
    F(VfGameApi, before_reload);
    F(VfGameApi, shutdown);

    K(VF_ABI_MAJOR);
    K(VF_ABI_MINOR);
    K(VF_OK);
    K(VF_ERR_UNKNOWN);
    K(VF_ERR_INVALID_ARG);
    K(VF_ERR_INVALID_HANDLE);
    K(VF_ERR_WRONG_PHASE);
    K(VF_ERR_NOT_FOUND);
    K(VF_ERR_ALREADY_EXISTS);
    K(VF_ERR_OUT_OF_MEMORY);
    K(VF_ERR_BUFFER_TOO_SMALL);
    K(VF_ERR_SCHEMA_MISMATCH);
    K(VF_ERR_ABI_MISMATCH);
    K(VF_ERR_NOT_LOADED);
    K(VF_ERR_CANCELLED);
    K(VF_ERR_GAME_PANIC);
    K(VF_ERR_VALIDATION);
    K(VF_ERR_NOT_IMPLEMENTED);
    K(VF_FIELD_BOOL);
    K(VF_FIELD_U8);
    K(VF_FIELD_U16);
    K(VF_FIELD_U32);
    K(VF_FIELD_U64);
    K(VF_FIELD_I8);
    K(VF_FIELD_I16);
    K(VF_FIELD_I32);
    K(VF_FIELD_I64);
    K(VF_FIELD_F32);
    K(VF_FIELD_F64);
    K(VF_FIELD_ENTITY);
    K(VF_FIELD_STRING_ID);
    K(VF_FIELD_IVEC3);
    K(VF_FIELD_VEC3);
    K(VF_FIELD_DVEC3);
    K(VF_FIELD_IBOX);
    K(VF_FIELD_TICK);
    K(VF_FIELD_VOXEL_STATE);
    K(VF_FIELD_REGISTRY_ID);
    K(VF_FIELD_STRUCT);
    K(VF_TYPE_FLAG_REPLICATED);
    K(VF_TYPE_FLAG_NO_SAVE);
    K(VF_TYPE_FLAG_TAG);
    K(VF_ACCESS_READ);
    K(VF_ACCESS_WRITE);
    K(VF_ACCESS_OPTIONAL_READ);
    K(VF_ACCESS_OPTIONAL_WRITE);
    K(VF_ACCESS_WITH);
    K(VF_ACCESS_WITHOUT);
    K(VF_ACCESS_LOOKUP);
    K(VF_SYSTEM_FLAG_MAIN_THREAD);
    K(VF_SYSTEM_FLAG_EXCLUSIVE);
    K(VF_SYSTEM_FLAG_VOXEL_READ);
    K(VF_SYSTEM_FLAG_VOXEL_EDIT);
    K(VF_PHASE_BEGIN_TICK);
    K(VF_PHASE_PRE_TICK);
    K(VF_PHASE_TICK);
    K(VF_PHASE_POST_TICK);
    K(VF_PHASE_WORLD_UPDATE);
    K(VF_PHASE_END_TICK);
    K(VF_CMD_KIND_COMMAND);
    K(VF_CMD_KIND_QUERY);
    K(VF_CMD_FLAG_AI_EXPOSED);
    K(VF_CMD_FLAG_DEV_ONLY);
    K(VF_CMD_FLAG_CHEAT);
    K(VF_CMD_FLAG_UNDOABLE);
    K(VF_CMD_FLAG_REQUIRES_PAUSE);
    K(VF_CMD_FLAG_LONG_RUNNING);
    K(VF_COST_CHEAP);
    K(VF_COST_MEDIUM);
    K(VF_COST_EXPENSIVE);
    K(VF_CHUNK_SIZE);
    K(VF_CHANNEL_STORAGE_PALETTED);
    K(VF_CHANNEL_STORAGE_DENSE);
    K(VF_CHANNEL_STORAGE_SPARSE);
    K(VF_CHANNEL_STORAGE_BITSET);
    K(VF_CHANNEL_AUTHORITATIVE);
    K(VF_CHANNEL_DERIVED);
    K(VF_CHANNEL_BLOCKS);
    K(VF_PRIORITY_CRITICAL);
    K(VF_PRIORITY_HIGH);
    K(VF_PRIORITY_NORMAL);
    K(VF_PRIORITY_LOW);
    K(VF_PRIORITY_IDLE);
    K(VF_LOG_TRACE);
    K(VF_LOG_DEBUG);
    K(VF_LOG_INFO);
    K(VF_LOG_WARN);
    K(VF_LOG_ERROR);
    K(VF_BODY_GROUND);
    K(VF_BODY_WALL);
    K(VF_BODY_CEILING);
    K(VF_BODY_CLIMB);
    K(VF_BODY_FLUID);
    K(VF_BODY_WAITING);
    K(VF_BODY_CAREFUL);
    K(VF_RAY_BLOCKS);
    K(VF_RAY_ENTITIES);
    K(VF_RAY_HIT_NONE);
    K(VF_RAY_HIT_BLOCK);
    K(VF_RAY_HIT_ENTITY);
    K(VF_ACTION_BUTTON);
    K(VF_ACTION_MOTION);
    K(VF_ACTION_DOWN);
    K(VF_ACTION_PRESSED);
    K(VF_ACTION_RELEASED);
    K(VF_MODE_CAPTURE_MOUSE);
    K(VF_MODE_PAUSE);
    return 0;
}
