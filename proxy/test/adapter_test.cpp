// The game probes every adapter with a throwaway device, then creates its own on the first one.
// vkd3d-proton gives adapters different vtables, so the proxy installs its hooks several times;
// the last device must still be treated by its real capabilities. usage: adaptertest <order>,
// adapter indices such as 010. Run it through run_proton_test.sh. Needs no compiled shaders.
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

static std::string ReadLog() {
    std::string s;
    if (FILE* f = fopen("legacygpu.log", "rb")) {
        char b[4096];
        for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) s.append(b, n);
        fclose(f);
    }
    return s;
}

static bool TestDevice(ID3D12Device* dev) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 o7 = {};
    dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &o7, sizeof(o7));
    Check(o7.MeshShaderTier == D3D12_MESH_SHADER_TIER_1, "game sees mesh shader tier 1");

    // A root signature with a mesh-visible table must get an emulation variant.
    D3D12_DESCRIPTOR_RANGE range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[2] = {};
    params[0].ParameterType = params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable = params[1].DescriptorTable = {1, &range};
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_MESH;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd = {2, params};
    ID3DBlob* blob = nullptr;
    ID3D12RootSignature *rs = nullptr, *crs = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(hr))
        hr = dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&rs));
    Check(SUCCEEDED(hr) && rs, "create mesh root signature");
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    rd.NumParameters = 1;
    hr = D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(hr))
        hr = dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&crs));
    Check(SUCCEEDED(hr) && crs, "create compute root signature");

    D3D12_INDIRECT_ARGUMENT_DESC arg = {};
    arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH;
    D3D12_COMMAND_SIGNATURE_DESC sd = {12, 1, &arg, 0};
    ID3D12CommandSignature* sig = nullptr;
    Check(SUCCEEDED(dev->CreateCommandSignature(&sd, nullptr, IID_PPV_ARGS(&sig))), "create mesh command signature");

    // The descriptor-table setters differ per adapter; each must reach its own implementation.
    D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    ID3D12DescriptorHeap* heap = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* cl = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12Fence* fence = nullptr;
    D3D12_COMMAND_QUEUE_DESC qd = {};
    dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
    dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    if (alloc) dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&cl));
    dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (!rs || !crs || !heap || !cl || !queue || !fence) {
        Check(false, "create list, heap, queue and fence");
        return false;
    }
    cl->SetDescriptorHeaps(1, &heap);
    cl->SetGraphicsRootSignature(rs);
    cl->SetGraphicsRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
    cl->SetGraphicsRootDescriptorTable(1, heap->GetGPUDescriptorHandleForHeapStart());
    cl->SetComputeRootSignature(crs);
    cl->SetComputeRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
    Check(SUCCEEDED(cl->Close()), "record descriptor tables");
    ID3D12CommandList* lists[] = {cl};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence, 1);
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    fence->SetEventOnCompletion(1, ev);
    Check(WaitForSingleObject(ev, 10000) == WAIT_OBJECT_0 && dev->GetDeviceRemovedReason() == S_OK, "execute list");
    return true;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const char* order = argc > 1 ? argv[1] : "010";
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return 2;
    std::vector<IDXGIAdapter1*> adapters;
    for (IDXGIAdapter1* a; factory->EnumAdapters1((UINT)adapters.size(), &a) == S_OK;) {
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        printf("adapter %zu: %ls\n", adapters.size(), d.Description);
        adapters.push_back(a);
    }
    size_t mark = 0;
    ID3D12Device* dev = nullptr;
    for (const char* c = order; *c; ++c) {
        if ((size_t)(*c - '0') >= adapters.size()) {
            printf("SKIP needs adapter %c\n", *c);
            return 77;
        }
        printf("-- device on adapter %c\n", *c);
        mark = ReadLog().size();
        dev = nullptr;
        HRESULT hr = D3D12CreateDevice(adapters[*c - '0'], D3D_FEATURE_LEVEL_12_2, IID_PPV_ARGS(&dev));
        Check(SUCCEEDED(hr) && dev, "create device at feature level 12_2");
        if (!dev) return 1;
        TestDevice(dev);
        if (c[1]) dev->Release();
    }
    std::string log = ReadLog().substr(mark);  // written while the last device was in use
    Check(log.find("mesh shader tier 10") == std::string::npos, "last device: real mesh tier is not the spoofed one");
    Check(log.find("registered proactive mesh emulation root signature") != std::string::npos,
          "last device: root signature has an emulation variant");
    Check(log.find("scratch state tracking=0") == std::string::npos, "last device: direct lists fully hooked");
    printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures != 0;
}
