#include "vf/vf_engine.h"

#include "app/engine.h"

extern "C" int vf_engine_run(void) {
    return vf::engine_run();
}
