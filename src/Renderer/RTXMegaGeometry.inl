// RTX Mega Geometry's retail D3D12 path: NVAPI triangle CLAS followed
// by a clustered BLAS. Reference: https://github.com/NVIDIA-RTX/RTXMG
// The engine's existing streamed hierarchy supplies the active cluster cut.
void Renderer::InitializeMegaGeometry() {
    if(!m_dxrDevice || NvAPI_Initialize()!=NVAPI_OK) return;
    m_nvapiInitialized=true;
    m_megaNativeDevice=m_dxrDevice;
    if(m_streamlineInitialized) {
        ComPtr<IUnknown> native;
        if(slGetNativeInterface(m_dxrDevice.Get(),reinterpret_cast<void**>(native.GetAddressOf()))==sl::Result::eOk) {
            ComPtr<ID3D12Device5> device;
            if(SUCCEEDED(native.As(&device))) m_megaNativeDevice=std::move(device);
        }
    }
    NVAPI_D3D12_RAYTRACING_CLUSTER_OPERATIONS_CAPS caps=NVAPI_D3D12_RAYTRACING_CLUSTER_OPERATIONS_CAP_NONE;
    const NvAPI_Status result=NvAPI_D3D12_GetRaytracingCaps(m_megaNativeDevice.Get(),
        NVAPI_D3D12_RAYTRACING_CAPS_TYPE_CLUSTER_OPERATIONS,&caps,sizeof(caps));
    m_megaGeometryAvailable=result==NVAPI_OK &&
        (caps&NVAPI_D3D12_RAYTRACING_CLUSTER_OPERATIONS_CAP_STANDARD)!=0;
    m_megaGeometryEnabled=!BackendArgument(L"--benchmark-no-mega-geometry");
    bool opcodeSupported=false;
    m_megaGeometryShadingAvailable=m_megaGeometryAvailable &&
        NvAPI_D3D12_IsNvShaderExtnOpCodeSupported(m_megaNativeDevice.Get(),NV_EXTN_OP_RT_GET_CLUSTER_ID,&opcodeSupported)==NVAPI_OK && opcodeSupported;
    LOG("RTX Mega Geometry: cluster ID shader support="<<m_megaGeometryShadingAvailable);
    LOG("RTX Mega Geometry: NVAPI cluster support="<<m_megaGeometryAvailable<<" status="<<int(result));
}

void Renderer::SetMegaGeometryEnabled(bool enabled) {
    enabled=enabled && !BackendArgument(L"--benchmark-no-mega-geometry");
    if(enabled==m_megaGeometryEnabled) return;
    m_megaGeometryEnabled=enabled;
    m_rtSceneDirty=true;
    for(auto& model:m_dynamicModels) RetireMegaGeometry(model);
    if(!enabled) {
        if(m_megaScratch) m_retiredResources.push_back(m_megaScratch);
        m_megaScratch.Reset();
        std::unordered_set<EngineRender::StreamedGeometry*> seen;
        for(auto& model:m_dynamicModels) {
            if(!model.streamedGeometry || !seen.insert(model.streamedGeometry.get()).second) continue;
            for(auto& page:model.streamedGeometry->pages)
                for(auto* buffer:{std::addressof(page.megaClasStorage),std::addressof(page.megaClasAddresses)})
                    if(*buffer) { m_retiredResources.push_back(*buffer);buffer->Reset(); }
        }
    }
}

void Renderer::RetireMegaGeometry(RenderDynamicModel& model) {
    for(auto& buffer:model.megaClasStorage) if(buffer) m_retiredResources.push_back(buffer);
    model.megaClasStorage.clear();
    if(model.megaBlas) m_retiredResources.push_back(model.megaBlas);
    model.megaBlas.Reset();
    if(model.megaHitIndices) m_retiredResources.push_back(model.megaHitIndices);
    model.megaHitIndices.Reset();
    model.megaBuildAttempted=false;
}

bool Renderer::TryBuildMegaGeometry(RenderDynamicModel& model) {
    if(!model.streamedGeometry || model.activeGeometryPages.empty() || !m_dxrCommandList ||
        !model.indexCount || model.indexCount/3>NVAPI_D3D12_RAYTRACING_MAXIMUM_GEOMETRY_INDEX)
        return false;
    using TriangleArgs=NVAPI_D3D12_RAYTRACING_ACCELERATION_STRUCTURE_MULTI_INDIRECT_TRIANGLE_CLUSTER_ARGS;
    using BlasArgs=NVAPI_D3D12_RAYTRACING_ACCELERATION_STRUCTURE_MULTI_INDIRECT_CLUSTER_ARGS;
    using Inputs=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_INPUTS;
    using Requirements=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_REQUIREMENTS_INFO;
    using Description=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_DESC;
    ComPtr<ID3D12GraphicsCommandList4> clusterCommands=m_dxrCommandList;
    if(m_streamlineInitialized) {
        ComPtr<IUnknown> native;
        if(slGetNativeInterface(m_dxrCommandList.Get(),reinterpret_cast<void**>(native.GetAddressOf()))==sl::Result::eOk) {
            ComPtr<ID3D12GraphicsCommandList4> commands;
            if(SUCCEEDED(native.As(&commands))) clusterCommands=std::move(commands);
        }
    }
    auto query=[&](const Inputs& inputs,Requirements& sizes) {
        NVAPI_GET_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_REQUIREMENTS_INFO_PARAMS p{};
        p.version=NVAPI_GET_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_REQUIREMENTS_INFO_PARAMS_VER;
        p.pInput=&inputs;p.pInfo=&sizes;
        const auto status=NvAPI_D3D12_GetRaytracingMultiIndirectClusterOperationRequirementsInfo(m_megaNativeDevice.Get(),&p);
        if(status!=NVAPI_OK) LOG("RTXMG size query failed: "<<int(status));
        return status==NVAPI_OK && sizes.resultDataMaxSizeInBytes!=0;
    };
    auto execute=[&](const Description& desc) {
        NVAPI_RAYTRACING_EXECUTE_MULTI_INDIRECT_CLUSTER_OPERATION_PARAMS p{};
        p.version=NVAPI_RAYTRACING_EXECUTE_MULTI_INDIRECT_CLUSTER_OPERATION_PARAMS_VER;
        p.pDesc=&desc;
        const auto status=NvAPI_D3D12_RaytracingExecuteMultiIndirectClusterOperation(clusterCommands.Get(),&p);
        if(status!=NVAPI_OK) LOG("RTXMG cluster build failed: "<<int(status));
        return status==NVAPI_OK;
    };
    auto gpuBuffer=[&](uint64_t size,D3D12_RESOURCE_STATES state) {
        return CreateBuffer((std::max)(size,256ull),D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,state,m_heapPropsDefault);
    };
    // NVAPI operations execute in command-list order. The UAV barrier after
    // each build makes the same scratch allocation available to the next one.
    auto scratchBuffer=[&](uint64_t size) {
        if(!m_megaScratch || m_megaScratch->GetDesc().Width<size) {
            const uint64_t previous=m_megaScratch?m_megaScratch->GetDesc().Width:0;
            const uint64_t growth=previous<=UINT64_MAX/2?previous*2:previous;
            const uint64_t capacity=(std::max)({size,growth,64ull*1024});
            auto storage=gpuBuffer(capacity,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if(!storage) return ComPtr<ID3D12Resource>{};
            if(m_megaScratch) m_retiredResources.push_back(m_megaScratch);
            m_megaScratch=std::move(storage);
            ++m_megaScratchAllocations;
        }
        return m_megaScratch;
    };
    auto buildPage=[&](EngineRender::GeometryPage& page,uint32_t clusterBase) {
        if(page.megaClasStorage && page.megaClasAddresses) {
            m_megaGeometryCacheHits+=page.clusters.size();
            return true;
        }
        for(auto* buffer:{std::addressof(page.megaClasStorage),std::addressof(page.megaClasAddresses)})
            if(*buffer) {m_retiredResources.push_back(*buffer);buffer->Reset();}
        if(!page.ready || page.vertices.size()!=page.sizes[0]/sizeof(Vertex) ||
            page.clusters.empty() || page.clusters.size()!=page.sizes[2]/sizeof(Meshlet)) return false;
        struct ClusterOffset {uint32_t vertex,index;};
        std::vector<XMFLOAT3> positions;
        std::vector<uint8_t> localIndices;
        std::vector<TriangleArgs> args;
        std::vector<ClusterOffset> offsets;
        for(size_t ci=0;ci<page.clusters.size();++ci) {
            const auto& cluster=page.clusters[ci];
            if(!cluster.VertexCount || cluster.VertexCount>64 ||
                !cluster.PrimitiveCount || cluster.PrimitiveCount>126) return false;
            offsets.push_back({uint32_t(positions.size()),uint32_t(localIndices.size())});
            TriangleArgs arg{};
            arg.clusterId=clusterBase+uint32_t(ci);
            arg.triangleCount=cluster.PrimitiveCount;
            arg.vertexCount=cluster.VertexCount;
            arg.indexFormat=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_INDEX_FORMAT_8BIT;
            arg.baseGeometryIndexAndFlags=arg.clusterId | NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_GEOMETRY_FLAG_OPAQUE;
            arg.indexBufferStride=sizeof(uint8_t);
            arg.vertexBufferStride=sizeof(XMFLOAT3);
            for(uint32_t i=0;i<cluster.VertexCount;++i) {
                if(cluster.LocalVertices[i]>=page.vertices.size()) return false;
                positions.push_back(page.vertices[cluster.LocalVertices[i]].position);
            }
            for(uint32_t i=0;i<cluster.PrimitiveCount;++i) {
                for(uint32_t k=0;k<3;++k) {
                    const uint32_t local=(cluster.PackedTriangles[i]>>(k*8))&255u;
                    if(local>=cluster.VertexCount) return false;
                    localIndices.push_back(uint8_t(local));
                }
            }
            args.push_back(arg);
        }
        auto positionBuffer=CreateStructuredBuffer(UINT(positions.size()),sizeof(XMFLOAT3),positions.data());
        auto localIndexBuffer=CreateStructuredBuffer(UINT(localIndices.size()),sizeof(uint8_t),localIndices.data());
        if(!positionBuffer || !localIndexBuffer) return false;
        for(size_t i=0;i<args.size();++i) {
            args[i].vertexBuffer=positionBuffer->GetGPUVirtualAddress()+uint64_t(offsets[i].vertex)*sizeof(XMFLOAT3);
            args[i].indexBuffer=localIndexBuffer->GetGPUVirtualAddress()+uint64_t(offsets[i].index)*sizeof(uint8_t);
        }
        auto argumentBuffer=CreateStructuredBuffer(UINT(args.size()),sizeof(TriangleArgs),args.data());
        if(!argumentBuffer) return false;
        Inputs clas{};
        clas.maxArgCount=UINT(args.size());
        clas.flags=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_FLAG_FAST_TRACE;
        clas.type=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_TYPE_BUILD_CLAS_FROM_TRIANGLES;
        clas.mode=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_MODE_IMPLICIT_DESTINATIONS;
        clas.trianglesDesc.vertexFormat=DXGI_FORMAT_R32G32B32_FLOAT;
        clas.trianglesDesc.maxGeometryIndexValue=clusterBase+UINT(args.size())-1;
        clas.trianglesDesc.maxUniqueGeometryCountPerArg=1;
        clas.trianglesDesc.maxTriangleCountPerArg=126;
        clas.trianglesDesc.maxVertexCountPerArg=64;
        clas.trianglesDesc.maxTotalTriangleCount=UINT(localIndices.size()/3);
        clas.trianglesDesc.maxTotalVertexCount=UINT(positions.size());
        Requirements sizes{};
        if(!query(clas,sizes)) return false;
        auto storage=gpuBuffer(sizes.resultDataMaxSizeInBytes,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        auto addresses=gpuBuffer(args.size()*sizeof(uint64_t),D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        auto scratch=scratchBuffer(sizes.scratchDataSizeInBytes);
        if(!storage || !addresses || !scratch) return false;
        for(const auto& buffer:{positionBuffer,localIndexBuffer,argumentBuffer,addresses,storage})
            m_retiredResources.push_back(buffer);
        Description desc{};
        desc.inputs=clas;
        desc.batchResultData=storage->GetGPUVirtualAddress();
        desc.batchScratchData=scratch->GetGPUVirtualAddress();
        desc.destinationAddressArray={addresses->GetGPUVirtualAddress(),sizeof(uint64_t)};
        desc.indirectArgArray={argumentBuffer->GetGPUVirtualAddress(),sizeof(TriangleArgs)};
        if(!execute(desc)) return false;
        D3D12_RESOURCE_BARRIER barriers[]={
            CD3DX12_RESOURCE_BARRIER::UAV(storage.Get()),
            CD3DX12_RESOURCE_BARRIER::UAV(scratch.Get()),
            CD3DX12_RESOURCE_BARRIER::Transition(addresses.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_GENERIC_READ)};
        m_commandList->ResourceBarrier(_countof(barriers),barriers);
        page.megaClasStorage=std::move(storage);
        page.megaClasAddresses=std::move(addresses);
        m_megaGeometryClusters+=args.size();
        return true;
    };

    auto& geometry=*model.streamedGeometry;
    // Stable mesh-local cluster IDs survive changes to the resident LOD cut.
    std::vector<uint32_t> clusterBases(geometry.pages.size());
    uint64_t totalClusters=0;
    for(size_t i=0;i<geometry.pages.size();++i) {
        clusterBases[i]=uint32_t(totalClusters);
        totalClusters+=geometry.pages[i].sizes[2]/sizeof(Meshlet);
        if(totalClusters>NVAPI_D3D12_RAYTRACING_MAXIMUM_GEOMETRY_INDEX) return false;
    }
    uint64_t clusterCount=0;
    for(uint32_t node:model.activeGeometryPages) {
        auto& page=geometry.pages[node];
        if(!buildPage(page,clusterBases[node])) return false;
        clusterCount+=page.clusters.size();
    }
    if(!clusterCount || clusterCount>UINT_MAX) return false;

    ComPtr<ID3D12Resource> hitIndices;
    if(m_megaGeometryShadingAvailable) {
        // Full cluster shading normally needs only the stable directory and
        // reordered active triangles. Preserve ordinary indices when another
        // rendering consumer uses the compatibility BLAS.
        const uint32_t originalIndexWords=IsVirtualTexturingIntegrated()?model.indexCount:0;
        const uint64_t directoryWords=uint64_t(originalIndexWords)+1+totalClusters*2;
        if(directoryWords+model.indexCount>UINT_MAX/4) return false;
        std::vector<uint32_t> words(size_t(directoryWords),0);
        words.reserve(size_t(directoryWords)+model.indexCount);
        words[originalIndexWords]=uint32_t(totalClusters);
        uint32_t baseVertex=0, firstIndex=0;
        for(uint32_t node:model.activeGeometryPages) {
            const auto& page=geometry.pages[node];
            if(page.indices.size()>model.indexCount-firstIndex) return false;
            if(originalIndexWords) {
                for(uint32_t index:page.indices) words[firstIndex++]=baseVertex+index;
            } else firstIndex+=uint32_t(page.indices.size());
            for(size_t ci=0;ci<page.clusters.size();++ci) {
                const auto& cluster=page.clusters[ci];
                const size_t entry=originalIndexWords+1+2ull*(clusterBases[node]+ci);
                words[entry]=uint32_t(words.size());
                words[entry+1]=cluster.PrimitiveCount;
                for(uint32_t i=0;i<cluster.PrimitiveCount;++i)
                    for(uint32_t k=0;k<3;++k)
                        words.push_back(baseVertex+cluster.LocalVertices[(cluster.PackedTriangles[i]>>(k*8))&255u]);
            }
            baseVertex+=uint32_t(page.sizes[0]/sizeof(Vertex));
        }
        if(firstIndex!=model.indexCount || words.size()!=directoryWords+model.indexCount) return false;
        auto staging=CreateStructuredBuffer(UINT(words.size()),sizeof(uint32_t),words.data());
        hitIndices=CreateBuffer(words.size()*sizeof(uint32_t),D3D12_RESOURCE_FLAG_NONE,
            D3D12_RESOURCE_STATE_COPY_DEST,m_heapPropsDefault);
        if(!staging || !hitIndices) return false;
        m_commandList->CopyBufferRegion(hitIndices.Get(),0,staging.Get(),0,words.size()*sizeof(uint32_t));
        auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(hitIndices.Get(),
            D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_GENERIC_READ);
        m_commandList->ResourceBarrier(1,&barrier);
        m_retiredResources.push_back(staging);
    }
    auto addresses=gpuBuffer(clusterCount*sizeof(uint64_t),D3D12_RESOURCE_STATE_COPY_DEST);
    if(!addresses) return false;
    Inputs blas{};
    blas.maxArgCount=1;
    blas.flags=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_FLAG_FAST_TRACE;
    blas.type=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_TYPE_BUILD_BLAS_FROM_CLAS;
    blas.mode=NVAPI_D3D12_RAYTRACING_MULTI_INDIRECT_CLUSTER_OPERATION_MODE_EXPLICIT_DESTINATIONS;
    blas.clasDesc.maxTotalClasCount=UINT(clusterCount);
    blas.clasDesc.maxClasCountPerArg=UINT(clusterCount);
    Requirements blasSizes{};
    if(!query(blas,blasSizes)) return false;
    auto scratch=scratchBuffer(blasSizes.scratchDataSizeInBytes);
    auto blasStorage=gpuBuffer(blasSizes.resultDataMaxSizeInBytes,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    auto destinations=gpuBuffer(sizeof(uint64_t),D3D12_RESOURCE_STATE_COPY_DEST);
    auto sizes=gpuBuffer(sizeof(uint32_t),D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if(!scratch || !blasStorage || !destinations || !sizes) return false;
    const uint64_t blasAddress=blasStorage->GetGPUVirtualAddress();
    auto destinationUpload=CreateStructuredBuffer(1,sizeof(uint64_t),&blasAddress);
    BlasArgs blasArg{UINT(clusterCount),0,addresses->GetGPUVirtualAddress()};
    auto blasArguments=CreateStructuredBuffer(1,sizeof(BlasArgs),&blasArg);
    if(!destinationUpload || !blasArguments) return false;
    for(const auto& buffer:{addresses,blasStorage,destinations,sizes,destinationUpload,blasArguments})
        m_retiredResources.push_back(buffer);
    uint64_t offset=0;
    for(uint32_t node:model.activeGeometryPages) {
        const auto& page=geometry.pages[node];
        const uint64_t bytes=page.clusters.size()*sizeof(uint64_t);
        m_commandList->CopyBufferRegion(addresses.Get(),offset,page.megaClasAddresses.Get(),0,bytes);
        offset+=bytes;
    }
    m_commandList->CopyBufferRegion(destinations.Get(),0,destinationUpload.Get(),0,sizeof(uint64_t));
    D3D12_RESOURCE_BARRIER barriers[]={
        CD3DX12_RESOURCE_BARRIER::Transition(addresses.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
        CD3DX12_RESOURCE_BARRIER::Transition(destinations.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS)};
    m_commandList->ResourceBarrier(_countof(barriers),barriers);
    Description desc{};
    desc.inputs=blas;
    desc.batchScratchData=scratch->GetGPUVirtualAddress();
    desc.destinationAddressArray={destinations->GetGPUVirtualAddress(),sizeof(uint64_t)};
    desc.resultSizeArray={sizes->GetGPUVirtualAddress(),sizeof(uint32_t)};
    desc.indirectArgArray={blasArguments->GetGPUVirtualAddress(),sizeof(BlasArgs)};
    if(!execute(desc)) return false;
    D3D12_RESOURCE_BARRIER buildBarriers[]={
        CD3DX12_RESOURCE_BARRIER::UAV(blasStorage.Get()),
        CD3DX12_RESOURCE_BARRIER::UAV(scratch.Get())};
    m_commandList->ResourceBarrier(_countof(buildBarriers),buildBarriers);
    // The pinned root begins in an upload allocation so it can render before
    // the streaming command list is available. Promote it once to local VRAM.
    D3D12_HEAP_PROPERTIES vertexHeap{};
    if(model.activeGeometryPages.size()==1 && model.vertexBuffer &&
        SUCCEEDED(model.vertexBuffer->GetHeapProperties(&vertexHeap,nullptr)) &&
        vertexHeap.Type==D3D12_HEAP_TYPE_UPLOAD) {
        auto& page=geometry.pages[model.activeGeometryPages.front()];
        auto gpuVertices=CreateBuffer(page.sizes[0],D3D12_RESOURCE_FLAG_NONE,
            D3D12_RESOURCE_STATE_COPY_DEST,m_heapPropsDefault);
        if(gpuVertices) {
            m_commandList->CopyBufferRegion(gpuVertices.Get(),0,model.vertexBuffer.Get(),0,page.sizes[0]);
            auto ready=CD3DX12_RESOURCE_BARRIER::Transition(gpuVertices.Get(),
                D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_GENERIC_READ);
            m_commandList->ResourceBarrier(1,&ready);
            m_retiredResources.push_back(model.vertexBuffer);
            if(page.buffers[0]==model.vertexBuffer) page.buffers[0]=gpuVertices;
            model.vertexBuffer=std::move(gpuVertices);
            model.vertexBufferView.BufferLocation=model.vertexBuffer->GetGPUVirtualAddress();
        }
    }
    model.megaBlas=std::move(blasStorage);
    model.megaHitIndices=std::move(hitIndices);
    for(uint32_t node:model.activeGeometryPages) model.megaClasStorage.push_back(geometry.pages[node].megaClasStorage);
    ++m_megaGeometryBuilds;
    return true;
}
