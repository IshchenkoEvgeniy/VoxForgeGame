#include "core/log.h"
#include "test.h"

#include <cstdio>

namespace vf::test {

void Runner::begin(const char* name) {
    current = name;
    std::printf("  %s\n", name);
}

void Runner::check(bool ok, const char* expr, const char* file, int line) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL [%s] %s:%d: %s\n", current, file, line, expr);
    }
}

} // namespace vf::test

int main() {
    vf::log::Config config;
    config.dir = "target/vf-test-logs/engine-tests";
    config.console = false;
    vf::log::init(config);

    vf::test::Runner t;
    run_ecs_tests(t);
    run_systems_tests(t);

    vf::log::shutdown();
    std::printf("%d checks, %d failures\n", t.checks, t.failures);
    return t.failures == 0 ? 0 : 1;
}
