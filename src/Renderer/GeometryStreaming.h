#pragma once

#if defined(_WIN32)
#include <future>
#include <mutex>

namespace EngineRender {
struct GeometryCacheFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::mutex mutex;
    ~GeometryCacheFile() { if(handle!=INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
struct GeometryPage {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Meshlet> clusters;
    std::array<uint64_t,3> sizes{};
    std::array<uint64_t,3> offsets{};
    std::shared_ptr<GeometryCacheFile> cache;
    std::future<std::vector<uint8_t>> pendingRead;
    float error = 0;
    XMFLOAT3 center{};
    float radius = 0;
    uint32_t left = UINT32_MAX, right = UINT32_MAX;
    bool IsLeaf() const { return left == UINT32_MAX; }
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 3> buffers;
    std::array<uint64_t, 3> uploaded{};
    uint64_t lastUsed = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource> megaClasStorage, megaClasAddresses;
    bool ready = false;
    bool readFailed = false;

    uint64_t Bytes() const { return sizes[0]+sizes[1]+sizes[2]; }
};
struct StreamedGeometry {
    std::vector<GeometryPage> pages; // Post-order tree; the final node is the pinned root.
};
}
#endif
