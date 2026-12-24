#include "dx12_characters.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace apmod {
namespace {

using dx12::ComPtr;
using dx12::Resource;

constexpr char shader[] = R"(
    cbuffer View : register(b0) {
        float2 rotation; float2 tilt; float zoom; float2 scale; float srgb;
    };
    Texture2D<float4> atlas : register(t0);
    SamplerState atlasSampler : register(s0);

    struct Surface {
        float4 position : SV_POSITION;
        float3 normal : NORMAL;
        float2 uv : TEXCOORD0;
    };

    float3 rotateY(float3 v) {
        return float3(rotation.x * v.x + rotation.y * v.z, v.y,
                      rotation.x * v.z - rotation.y * v.x);
    }

    float3 rotateX(float3 v) {
        return float3(v.x, tilt.x * v.y + tilt.y * v.z,
                      tilt.x * v.z - tilt.y * v.y);
    }

    Surface vs(float3 position : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0) {
        float3 p = rotateY(position);
        float3 n = rotateY(normal);
        [branch] if (tilt.y != 0) {
            p = rotateX(p);
            n = rotateX(n);
        }
        float2 screen = p.xy * scale;
        [branch] if (zoom != 1) screen *= zoom;
        Surface result;
        result.position = float4(screen, 0.5 - 0.5 * p.z, 1.0);
        result.normal = n;
        result.uv = uv;
        return result;
    }

    float4 ps(Surface surface) : SV_TARGET {
        float4 color = atlas.Sample(atlasSampler, surface.uv);
        clip(color.a - 0.5);
        float3 n = normalize(surface.normal);
        float3 light = normalize(float3(-0.32, 0.68, 0.78));
        float key = saturate(0.8 * dot(n, light) + 0.2);
        float rim = 1.0 - saturate(abs(n.z));
        float3 lit = color.rgb * (0.73 + 0.30 * key) + float3(0.065, 0.075, 0.10) * rim * rim;
        // An sRGB SRV decodes on sample, but our UNORM output does not re-encode.
        lit = saturate(lit);
        if (srgb) lit = (lit <= 0.0031308) ? 12.92 * lit : 1.055 * pow(lit, 1.0 / 2.4) - 0.055;
        return float4(lit, 1.0);
    }
)";

ComPtr<ID3D12RootSignature> character_root(ID3D12Device* device) {
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, 8};
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &range};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    // Point sampling keeps adjacent palette entries from bleeding into one another.
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC desc{2, params, 1, &sampler,
                                   D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    return dx12::create_root_signature(device, desc);
}

ComPtr<ID3D12PipelineState> character_pipeline(ID3D12Device* device, ID3D12RootSignature* root) {
    auto vs = dx12::compile_shader(shader, "vs", "vs_5_0");
    auto ps = dx12::compile_shader(shader, "ps", "ps_5_0");
    const D3D12_INPUT_ELEMENT_DESC inputs[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, position),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, normal),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(MeshVertex, uv),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = root;
    pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pso.InputLayout = {inputs, 3};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.DepthStencilState.DepthEnable = TRUE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pso.BlendState.RenderTarget[0] = {FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
                                     D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
                                     D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.SampleMask = UINT_MAX;
    pso.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pipeline;
    dx12::check(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pipeline)), "CreateGraphicsPipelineState");
    return pipeline;
}

struct BufferUpload {
    UINT64 offset;
    UINT bytes;
};

struct PartInput {
    const std::vector<MeshVertex>* vertices;
    const std::vector<std::uint32_t>* indices;
    const std::vector<Bone>* bones;
    const std::vector<SkinWeights>* skin;
    std::size_t texture;
};

struct PartUpload {
    BufferUpload vertices, indices, weights;
    dx12::TextureUpload texture;
};

std::vector<PartInput> describe_parts(const CharacterModel& model) {
    std::vector<PartInput> parts;
    if (model.parts.empty()) {
        parts.push_back({&model.vertices, &model.indices, &model.bones, &model.skin, model.texture});
    } else {
        parts.reserve(model.parts.size());
        for (const auto& part : model.parts)
            parts.push_back({&part.vertices, &part.indices, &part.bones, &part.skin, part.texture});
    }
    return parts;
}

Resource upload_buffer(ID3D12Device* device, ID3D12GraphicsCommandList* list, const void* data,
                       BufferUpload range, D3D12_RESOURCE_STATES state, const dx12::UploadBuffer& staging) {
    auto buffer = dx12::buffer(device, range.bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    std::memcpy(staging.mapped + range.offset, data, range.bytes);
    list->CopyBufferRegion(buffer.Get(), 0, staging.resource.Get(), range.offset, range.bytes);
    dx12::transition(list, buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, state);
    return buffer;
}

} // namespace

Dx12Characters::Dx12Characters(ID3D12Device* device, ID3D12CommandQueue* queue, const ResidentSet& resources,
                               const std::vector<CharacterModel>& models, UINT64 gpu_budget) {
    if (!device || !queue || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
        throw std::runtime_error("character upload requires a device and direct queue");
    if (models.empty() || models.size() > 4) throw std::runtime_error("expected one to four characters");
    UINT64 staging_size = 0;
    const auto plan_buffer = [&](UINT bytes) {
        const BufferUpload range{staging_size, bytes};
        staging_size += bytes;
        memory_.default_bytes += dx12::buffer_allocation_size(device, bytes, D3D12_RESOURCE_STATE_COPY_DEST);
        return range;
    };
    std::vector<std::vector<PartUpload>> uploads(models.size());
    std::size_t descriptors = 0;
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto parts = describe_parts(models[i]);
        if (parts.empty() || parts.size() > 64) throw std::runtime_error("invalid character part count");
        descriptors += parts.size();
        uploads[i].resize(parts.size());
        for (std::size_t j = 0; j < parts.size(); ++j) {
            const auto& part = parts[j];
            if (part.texture >= resources.assets.size()) throw std::runtime_error("invalid character texture index");
            if (part.vertices->empty() || part.indices->empty() || part.indices->size() % 3 != 0 ||
                part.vertices->size() > UINT_MAX / sizeof(MeshVertex) ||
                part.indices->size() > UINT_MAX / sizeof(std::uint32_t))
                throw std::runtime_error("invalid character geometry size");
            for (auto index : *part.indices) {
                if (index >= part.vertices->size()) throw std::runtime_error("invalid character vertex index");
            }
            auto& upload = uploads[i][j];
            upload.vertices = plan_buffer(static_cast<UINT>(part.vertices->size() * sizeof(MeshVertex)));
            upload.indices = plan_buffer(static_cast<UINT>(part.indices->size() * sizeof(std::uint32_t)));
            if (!part.bones->empty()) {
                if (part.bones->size() > max_bones || part.skin->size() != part.vertices->size() ||
                    part.vertices->size() > 65535 * 64) throw std::runtime_error("invalid skin size");
                for (const auto& skin : *part.skin) {
                    for (auto joint : skin.joints) {
                        if (joint >= part.bones->size()) throw std::runtime_error("invalid skin joint");
                    }
                }
                upload.weights = plan_buffer(static_cast<UINT>(part.skin->size() * sizeof(SkinWeights)));
                memory_.default_bytes += dx12::buffer_allocation_size(device, upload.vertices.bytes,
                                                                      D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                const auto bytes = part.bones->size() * sizeof(BoneMatrix);
                if (bytes > palette_stride_) palette_stride_ = bytes;
                palette_parts_ = std::max(palette_parts_, parts.size());
            }
            upload.texture = dx12::plan_texture(device, resources.assets[part.texture], staging_size);
            memory_.default_bytes += dx12::allocation_size(device, upload.texture.desc);
        }
    }
    const auto palette_size = palette_count * palette_parts_ * palette_stride_;
    if (palette_size) memory_.palette_bytes = dx12::buffer_allocation_size(device, palette_size,
                                                                          D3D12_RESOURCE_STATE_GENERIC_READ);
    memory_.staging_bytes = dx12::buffer_allocation_size(device, staging_size, D3D12_RESOURCE_STATE_GENERIC_READ);
    memory_.budget = dx12::memory_budget(device);
    memory_.budget.require(memory_.default_bytes, memory_.palette_bytes + memory_.staging_bytes, gpu_budget);

    slots_.resize(models.size());
    root_ = character_root(device);
    pipeline_ = character_pipeline(device, root_.Get());
    heap_ = dx12::create_srv_heap(device, static_cast<UINT>(descriptors));
    const auto stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu = heap_->GetCPUDescriptorHandleForHeapStart();
    auto gpu = heap_->GetGPUDescriptorHandleForHeapStart();

    ComPtr<ID3D12CommandAllocator> allocator;
    auto list = dx12::create_direct_list(device, allocator, nullptr);
    const dx12::UploadBuffer staging(device, staging_size);
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto parts = describe_parts(models[i]);
        auto& slot = slots_[i];
        slot.parts.resize(parts.size());
        for (std::size_t j = 0; j < parts.size(); ++j) {
            const auto& part = parts[j];
            const auto& upload = uploads[i][j];
            auto& target = slot.parts[j];
            auto vertex_state = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
            if (!part.bones->empty()) {
                target.bones = *part.bones;
                vertex_state |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                target.buffers.weights = upload_buffer(device, list.Get(), part.skin->data(), upload.weights,
                                                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, staging);
                target.skinned = dx12::buffer(device, upload.vertices.bytes, D3D12_HEAP_TYPE_DEFAULT,
                                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            }
            target.buffers.vertices = upload_buffer(device, list.Get(), part.vertices->data(), upload.vertices,
                                                    vertex_state, staging);
            target.buffers.indices = upload_buffer(device, list.Get(), part.indices->data(), upload.indices,
                                                   D3D12_RESOURCE_STATE_INDEX_BUFFER, staging);
            target.buffers.texture = dx12::upload_texture(device, list.Get(), upload.texture, cpu,
                                                          D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, staging);
            const auto format = upload.texture.desc.Format;
            target.srgb = format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                          format == DXGI_FORMAT_BC1_UNORM_SRGB || format == DXGI_FORMAT_BC2_UNORM_SRGB ||
                          format == DXGI_FORMAT_BC3_UNORM_SRGB || format == DXGI_FORMAT_BC7_UNORM_SRGB;
            target.vertex_view = {target.buffers.vertices->GetGPUVirtualAddress(), upload.vertices.bytes, sizeof(MeshVertex)};
            target.index_view = {target.buffers.indices->GetGPUVirtualAddress(), upload.indices.bytes, DXGI_FORMAT_R32_UINT};
            target.index_count = static_cast<UINT>(part.indices->size());
            target.srv = gpu;
            cpu.ptr += stride;
            gpu.ptr += stride;
        }
    }
    if (palette_size) {
        skinner_.emplace(device);
        palettes_ = dx12::buffer(device, palette_size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        const D3D12_RANGE no_read{};
        dx12::check(palettes_->Map(0, &no_read, &mapped_), "Map bone palettes");
    }
    dx12::execute_and_wait(device, queue, list.Get());
}

D3D12_VERTEX_BUFFER_VIEW Dx12Characters::pose_part(ID3D12GraphicsCommandList* list, std::size_t slot,
                                                  std::size_t index, float pose, std::size_t page) {
    if (!list || slot >= slots_.size() || index >= slots_[slot].parts.size() ||
        page >= palette_count || !(pose >= -1 && pose <= 1))
        throw std::runtime_error("invalid character pose parameters");
    auto& model = slots_[slot].parts[index];
    auto view = model.vertex_view;
    if (!model.skinned || pose == 0) return view;
    view.BufferLocation = model.skinned->GetGPUVirtualAddress();
    if (pose == model.cached_pose) {
        ++stats_.reused;
        return view;
    }

    // Compose in cached memory: reading parent transforms from an upload heap can be very slow.
    BonePalette palette;
    build_palette(model.bones, pose, palette);
    const auto offset = (page * palette_parts_ + index) * palette_stride_;
    std::memcpy(static_cast<std::byte*>(mapped_) + offset, palette.data(), model.bones.size() * sizeof(BoneMatrix));
    constexpr auto vb = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    if (model.cached_pose != 0) dx12::transition(list, model.skinned.Get(), vb, uav);
    skinner_->dispatch(list, view.SizeInBytes / view.StrideInBytes, model.vertex_view.BufferLocation,
                       model.buffers.weights->GetGPUVirtualAddress(), palettes_->GetGPUVirtualAddress() + offset,
                       view.BufferLocation);
    dx12::transition(list, model.skinned.Get(), uav, vb);
    model.cached_pose = pose;
    ++stats_.dispatches;
    return view;
}

D3D12_VERTEX_BUFFER_VIEW Dx12Characters::pose_vertices(ID3D12GraphicsCommandList* list, std::size_t slot,
                                                       float pose, std::size_t page) {
    return pose_part(list, slot, 0, pose, page);
}

void Dx12Characters::pose_model(ID3D12GraphicsCommandList* list, std::size_t slot, float pose, std::size_t page) {
    if (slot >= slots_.size()) throw std::runtime_error("invalid character pose parameters");
    for (std::size_t part = 0; part < slots_[slot].parts.size(); ++part) pose_part(list, slot, part, pose, page);
}

void Dx12Characters::draw(ID3D12GraphicsCommandList* list, std::size_t slot, float yaw_radians, float aspect,
                           float pose, std::size_t page, float pitch_radians, float zoom) {
    if (!std::isfinite(yaw_radians) || !std::isfinite(pitch_radians) ||
        !std::isfinite(aspect) || aspect <= 0 || !std::isfinite(zoom) || zoom <= 0)
        throw std::runtime_error("invalid character draw parameters");
    if (slot >= slots_.size() || slots_[slot].parts.empty()) throw std::runtime_error("invalid character slot");
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (std::size_t index = 0; index < slots_[slot].parts.size(); ++index) {
        const auto vertices = pose_part(list, slot, index, pose, page);
        const auto& model = slots_[slot].parts[index];
        list->SetPipelineState(pipeline_.Get());
        list->SetGraphicsRootSignature(root_.Get());
        list->SetDescriptorHeaps(1, heap_.GetAddressOf());
        // Fit the unit square to the shorter viewport dimension, including portrait views.
        const float view[] = {std::cos(yaw_radians), std::sin(yaw_radians),
                              std::cos(pitch_radians), std::sin(pitch_radians), zoom,
                              aspect > 1.0f ? 1.0f / aspect : 1.0f, aspect < 1.0f ? aspect : 1.0f,
                              model.srgb ? 1.0f : 0.0f};
        list->SetGraphicsRoot32BitConstants(0, static_cast<UINT>(std::size(view)), view, 0);
        list->SetGraphicsRootDescriptorTable(1, model.srv);
        list->IASetVertexBuffers(0, 1, &vertices);
        list->IASetIndexBuffer(&model.index_view);
        list->DrawIndexedInstanced(model.index_count, 1, 0, 0, 0);
    }
}

} // namespace apmod
