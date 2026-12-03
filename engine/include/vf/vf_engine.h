/*
 * vf_engine.h — host-facing entry point of vfengine.dll (used by vfhost.exe only).
 * Games never include this header; their contract is vf_api.h.
 */
#ifndef VF_ENGINE_H
#define VF_ENGINE_H

#if defined(_WIN32)
#if defined(VF_ENGINE_BUILD)
#define VF_ENGINE_API __declspec(dllexport)
#else
#define VF_ENGINE_API __declspec(dllimport)
#endif
#else
#define VF_ENGINE_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Runs the engine until exit. Command-line arguments are read from the OS (UTF-8 on all platforms).
 * Returns the process exit code: 0 = ok, 1 = runtime error, 2 = bad arguments / startup failure. */
VF_ENGINE_API int vf_engine_run(void);

#ifdef __cplusplus
}
#endif

#endif /* VF_ENGINE_H */
