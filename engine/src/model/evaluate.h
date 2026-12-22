#pragma once

#include "core/types.h"
#include "model/model.h"

#include <memory>
#include <string>
#include <vector>

// Results of modifier stacks (ADR-046): Part::result is a cache of what the stack gives for the
// current source voxels. Commands and queries bring it up to date before they look at a model
// (evaluate); the editor window does it in the background and shows the previous result meanwhile.
namespace vf::model {

// Brings Part::result of every part up to date. Parts whose inputs did not change cost nothing.
void evaluate(Model& m, jobs::Pool* pool);

// The first `count` modifiers of a part (disabled ones are skipped) applied to its source voxels.
// Failed modifiers are skipped and reported in `errors`.
void evaluate_stack(const Model& m, const Part& part, usize count, jobs::Pool* pool, voxel::Volume* out,
                    std::vector<std::pair<u32, std::string>>* errors);

// Why modifier `id` of an up-to-date part was skipped; nullptr if it was applied.
const std::string* modifier_error(const Part& p, u32 id);

// True if a boolean in the stack of `part` may refer to `operand`: `operand` does not depend on
// `part` itself through its own booleans.
bool operand_allowed(const Model& m, u32 part, u32 operand);
// Part `gone` was removed; its role in booleans passes to `successor` (0: to nobody). References
// that would make a cycle are cleared too.
void replace_operand(Model& m, u32 gone, u32 successor);

// Evaluates one document in the background, at most one job at a time (the editor window).
class BackgroundEvaluator {
  public:
    // Main thread, every frame: takes a finished result and starts the next job if the model has
    // changed since. `doc` tells documents apart; m = nullptr: nothing to show.
    void update(Model* m, u32 doc, jobs::Pool& pool);
    bool busy() const { return m_job != nullptr; }

  private:
    struct Job;
    std::shared_ptr<Job> m_job; // the running job holds a reference of its own
};

} // namespace vf::model
