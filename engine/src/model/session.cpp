#include "model/session.h"

namespace vf::model {

Document& Session::create(Model model) {
    auto doc = std::make_unique<Document>();
    doc->id = m_next_id++;
    doc->model = std::move(model);
    doc->active_part = doc->model.parts.empty() ? 0 : doc->model.parts.front().id;
    m_active = doc->id;
    m_docs.push_back(std::move(doc));
    return *m_docs.back();
}

Document* Session::find(u32 id) const {
    for (const auto& d : m_docs) {
        if (d->id == id) {
            return d.get();
        }
    }
    return nullptr;
}

bool Session::close(u32 id) {
    for (auto it = m_docs.begin(); it != m_docs.end(); ++it) {
        if ((*it)->id == id) {
            m_docs.erase(it);
            if (m_active == id) {
                m_active = m_docs.empty() ? 0 : m_docs.back()->id;
            }
            return true;
        }
    }
    return false;
}

} // namespace vf::model
