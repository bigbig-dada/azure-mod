#include "dx12_skinner.hpp"

namespace apmod {

Dx12Skinner::Dx12Skinner(ID3D12Device* device) {
    static constexpr char shader[] = R"(
        struct Vertex { float3 position; float3 normal; float2 uv; };
        struct Bone { float4 r0; float4 r1; float4 r2; };
        StructuredBuffer<Vertex> vertices : register(t0);
        StructuredBuffer<uint2> weights : register(t1);
        StructuredBuffer<Bone> palette : register(t2);
        RWStructuredBuffer<Vertex> outputVertices : register(u0);
        cbuffer Params : register(b0) { uint vertexCount; };

        [numthreads(64, 1, 1)]
        void main(uint3 id : SV_DispatchThreadID) {
            uint i = id.x;
            if (i >= vertexCount) return;

            uint2 skin = weights[i];
            Bone blend = (Bone)0;
            [branch] if (skin.y == 255u) {
                blend = palette[skin.x & 255u];
            } else {
                [unroll] for (uint shift = 0; shift < 32; shift += 8) {
                    uint w = (skin.y >> shift) & 255u;
                    [branch] if (w != 0) {
                        Bone b = palette[(skin.x >> shift) & 255u];
                        float factor = w / 255.0f;
                        blend.r0 += factor * b.r0;
                        blend.r1 += factor * b.r1;
                        blend.r2 += factor * b.r2;
                    }
                }
            }

            Vertex v = vertices[i];
            float4 p = float4(v.position, 1);
            v.position = float3(dot(blend.r0, p), dot(blend.r1, p), dot(blend.r2, p));
            float3 n = float3(dot(blend.r0.xyz, v.normal), dot(blend.r1.xyz, v.normal),
                              dot(blend.r2.xyz, v.normal));
            // Opposing rotations can cancel even a valid bind normal.
            if (dot(n, n) < 1e-12f) n = v.normal;
            float len2 = dot(n, n);
            v.normal = len2 > 0 ? n * rsqrt(len2) : float3(0, 0, 1);
            outputVertices[i] = v;
        }
    )";
    auto code = dx12::compile_shader(shader, "main", "cs_5_0");
    D3D12_ROOT_PARAMETER params[5]{};
    for (UINT i = 0; i < 3; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[i].Descriptor = {i, 0};
    }
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    params[3].Descriptor = {0, 0};
    params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[4].Constants = {0, 0, 1};
    D3D12_ROOT_SIGNATURE_DESC desc{5, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    root_ = dx12::create_root_signature(device, desc);
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = root_.Get();
    pso.CS = {code->GetBufferPointer(), code->GetBufferSize()};
    dx12::check(device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&pipeline_)), "CreateComputePipelineState");
}

void Dx12Skinner::dispatch(ID3D12GraphicsCommandList* list, UINT vertex_count,
                           D3D12_GPU_VIRTUAL_ADDRESS vertices, D3D12_GPU_VIRTUAL_ADDRESS weights,
                           D3D12_GPU_VIRTUAL_ADDRESS palette, D3D12_GPU_VIRTUAL_ADDRESS output) const {
    if (!vertex_count) return;
    list->SetComputeRootSignature(root_.Get());
    list->SetPipelineState(pipeline_.Get());
    list->SetComputeRootShaderResourceView(0, vertices);
    list->SetComputeRootShaderResourceView(1, weights);
    list->SetComputeRootShaderResourceView(2, palette);
    list->SetComputeRootUnorderedAccessView(3, output);
    list->SetComputeRoot32BitConstant(4, vertex_count, 0);
    list->Dispatch(1 + (vertex_count - 1) / 64, 1, 1);
}

} // namespace apmod
