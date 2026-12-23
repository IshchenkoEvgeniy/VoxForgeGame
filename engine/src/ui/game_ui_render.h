#pragma once

#include "render/buffer.h"
#include "ui/game_ui.h"

#include <RmlUi/Core/RenderInterface.h>
#include <unordered_map>

namespace vf::ui {

// RmlUi draws into a list; the list becomes Vulkan commands later. So the interface runs without a GPU,
// and a picture may be rendered between the two.
class UiRenderer final : public Rml::RenderInterface {
  public:
    void set_loader(GameUi::LoadPicture load, void* user) {
        m_load = load;
        m_user = user;
    }
    void begin(u32 width, u32 height); // empties the list
    bool prepare(render::Renderer& r, std::string* error);
    void record(VkCommandBuffer cmd);
    void release_gpu();

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& size, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i size) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override { m_scissor = enable; }
    void SetScissorRegion(Rml::Rectanglei region) override { m_region = region; }
    void SetTransform(const Rml::Matrix4f* transform) override;

    static constexpr u32 kIconSide = 96;      // of pictures that the host makes
    static constexpr u32 kPortraitSide = 288; // of a model that wears something, shown larger

  private:
    struct Mesh {
        std::vector<Rml::Vertex> vertices;
        std::vector<u32> indices;
        render::HostBuffer buffer; // vertices, then indices
        u32 count = 0;
    };
    struct Picture {
        std::string source; // not loaded yet
        std::vector<u8> rgba;
        render::HostBuffer buffer;
        u32 width = 0, height = 0;
        bool failed = false;
        bool sharp = false; // a file: pixel art keeps its squares
    };
    struct Draw {
        u64 mesh, picture;
        f32 x, y;
        bool scissor;
        Rml::Rectanglei region;
        i32 transform; // index, -1: none
    };
    bool make_pipeline(std::string* error);
    bool upload(render::HostBuffer* b, const void* a, usize a_bytes, const void* c, usize c_bytes,
                std::string* error);
    void drop(render::HostBuffer& b);

    GameUi::LoadPicture m_load = nullptr;
    void* m_user = nullptr;
    render::Renderer* m_renderer = nullptr;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    std::unordered_map<u64, Mesh> m_meshes;
    std::unordered_map<u64, Picture> m_pictures;
    u64 m_next = 1, m_frame = 0;
    std::vector<Draw> m_draws;
    std::vector<Rml::Matrix4f> m_transforms;
    std::vector<std::pair<u64, render::HostBuffer>> m_dropped; // frame it was last needed in
    u32 m_width = 0, m_height = 0;
    bool m_scissor = false;
    Rml::Rectanglei m_region{};
    i32 m_transform = -1;
};

} // namespace vf::ui
