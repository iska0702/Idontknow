// Temporary page backing is deleted by Windows when the last reader closes it.
static void CacheGeometryPages(EngineRender::StreamedGeometry& geometry) {
    wchar_t directory[MAX_PATH]{}, filename[MAX_PATH]{};
    const DWORD length=GetTempPathW(MAX_PATH,directory);
    if(!length || length>=MAX_PATH || !GetTempFileNameW(directory,L"idk",0,filename)) return;
    auto cache=std::make_shared<EngineRender::GeometryCacheFile>();
    cache->handle=CreateFileW(filename,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_RANDOM_ACCESS,nullptr);
    if(cache->handle==INVALID_HANDLE_VALUE) { DeleteFileW(filename); return; }
    uint64_t offset=0;
    for(size_t level=0;level+1<geometry.pages.size();++level) {
        auto& page=geometry.pages[level];
        const void* data[]={page.vertices.data(),page.indices.data(),page.clusters.data()};
        for(unsigned i=0;i<3;++i) {
            page.offsets[i]=offset;
            uint64_t written=0;
            while(written<page.sizes[i]) {
                const DWORD chunk=DWORD((std::min)(page.sizes[i]-written,8ull*1024*1024));
                DWORD actual=0;
                if(!WriteFile(cache->handle,static_cast<const uint8_t*>(data[i])+written,chunk,&actual,nullptr)
                    || actual!=chunk) return;
                written+=actual;
            }
            offset+=written;
        }
    }
    for(size_t level=0;level+1<geometry.pages.size();++level) {
        auto& page=geometry.pages[level];
        page.cache=cache;
        std::vector<Renderer::Vertex>().swap(page.vertices);
        std::vector<uint32_t>().swap(page.indices);
        std::vector<Renderer::Meshlet>().swap(page.clusters);
    }
}

bool Renderer::InitializeStreamedGeometry(RenderDynamicModel& model,
    const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
    // Small meshes cost less to render directly than to maintain a streaming hierarchy.
    if (indices.size() < 1536) return false;
    for (const auto& vertex : vertices) {
        if (!std::isfinite(vertex.position.x) || !std::isfinite(vertex.position.y) ||
            !std::isfinite(vertex.position.z) || !std::isfinite(vertex.normal.x) ||
            !std::isfinite(vertex.normal.y) || !std::isfinite(vertex.normal.z) ||
            !std::isfinite(vertex.color.z) || !std::isfinite(vertex.color.w)) return false;
    }
    auto geometry = std::make_shared<EngineRender::StreamedGeometry>();
    // OBJ and FBX importers emit duplicated corner vertices. Weld identical
    // position/normal/UV attributes before simplification, preserving seams.
    std::vector<uint32_t> remap(vertices.size()), weldedIndices(indices.size());
    const size_t weldedCount = meshopt_generateVertexRemap(remap.data(), indices.data(),
        indices.size(), vertices.data(), vertices.size(), sizeof(Vertex));
    std::vector<Vertex> weldedVertices(weldedCount);
    meshopt_remapVertexBuffer(weldedVertices.data(), vertices.data(), vertices.size(), sizeof(Vertex), remap.data());
    meshopt_remapIndexBuffer(weldedIndices.data(), indices.data(), indices.size(), remap.data());

    // Build a spatial binary hierarchy from the original triangles. Each
    // parent independently simplifies its complete region with locked borders,
    // so a cut can mix different depths without cracks between neighbours.
    const float weights[] = {.5f,.5f,.5f,0.f,0.f,2.f,2.f};
    constexpr size_t leafTriangles = 512;
    auto build = [&](auto&& self, std::vector<uint32_t> source, unsigned depth) -> uint32_t {
        EngineRender::GeometryPage page;
        XMFLOAT3 low=weldedVertices[source.front()].position, high=low;
        for(uint32_t index:source) {
            const auto v=weldedVertices[index].position;
            low={(std::min)(low.x,v.x),(std::min)(low.y,v.y),(std::min)(low.z,v.z)};
            high={(std::max)(high.x,v.x),(std::max)(high.y,v.y),(std::max)(high.z,v.z)};
        }
        page.center={(low.x+high.x)*.5f,(low.y+high.y)*.5f,(low.z+high.z)*.5f};
        for(uint32_t index:source) {
            const auto v=weldedVertices[index].position;
            const float x=v.x-page.center.x,y=v.y-page.center.y,z=v.z-page.center.z;
            page.radius=(std::max)(page.radius,std::sqrt(x*x+y*y+z*z));
        }
        if(source.size()/3>leafTriangles && depth<16 && std::isfinite(page.radius)) {
            const float extents[]={high.x-low.x,high.y-low.y,high.z-low.z};
            unsigned axis=unsigned(std::max_element(extents,extents+3)-extents);
            auto coord=[&](uint32_t index) {
                const auto& v=weldedVertices[index].position;
                return axis==0?v.x:axis==1?v.y:v.z;
            };
            std::vector<uint32_t> order(source.size()/3);
            for(uint32_t i=0;i<order.size();++i) order[i]=i;
            auto center=[&](uint32_t triangle) {
                return (double(coord(source[triangle*3]))+coord(source[triangle*3+1])+coord(source[triangle*3+2]))/3.;
            };
            const size_t middle=order.size()/2;
            std::nth_element(order.begin(),order.begin()+middle,order.end(),
                [&](uint32_t a,uint32_t b){return center(a)<center(b);});
            std::vector<uint32_t> left,right;
            left.reserve(middle*3);right.reserve((order.size()-middle)*3);
            for(size_t i=0;i<order.size();++i) {
                auto& child=i<middle?left:right;
                const auto offset=order[i]*3;
                child.insert(child.end(),source.begin()+offset,source.begin()+offset+3);
            }
            page.left=self(self,std::move(left),depth+1);
            page.right=self(self,std::move(right),depth+1);
            std::vector<uint32_t> simplified(source.size());
            float error=0;
            const size_t target=(std::max)(size_t(3),size_t(source.size()*(depth==0?.12f:.35f))/3*3);
            const size_t count=meshopt_simplifyWithAttributes(simplified.data(),source.data(),
                source.size(),&weldedVertices.front().position.x,weldedCount,sizeof(Vertex),
                &weldedVertices.front().normal.x,sizeof(Vertex),weights,7,nullptr,target,
                page.radius*.15f,meshopt_SimplifyLockBorder|meshopt_SimplifySparse|meshopt_SimplifyErrorAbsolute,&error);
            if(count>=3 && count<source.size() && std::isfinite(error)) {
                simplified.resize(count);
                source=std::move(simplified);
            } else error=0;
            page.error=(std::max)({error,page.radius*.0001f,geometry->pages[page.left].error,geometry->pages[page.right].error});
        }
        page.indices=std::move(source);
        // A sparse local remap avoids reserving the complete source vertex
        // array for every small region of a large mesh.
        std::unordered_map<uint32_t,uint32_t> localVertices;
        localVertices.reserve((std::min)(page.indices.size(),weldedVertices.size()));
        page.vertices.reserve((std::min)(page.indices.size(),weldedVertices.size()));
        for(auto& index:page.indices) {
            auto [entry,inserted]=localVertices.try_emplace(index,uint32_t(page.vertices.size()));
            if(inserted) page.vertices.push_back(weldedVertices[index]);
            index=entry->second;
        }
        BuildMeshlets(page.vertices,page.indices,page.clusters);
        page.sizes={page.vertices.size()*sizeof(Vertex),page.indices.size()*sizeof(uint32_t),
            page.clusters.size()*sizeof(Meshlet)};
        geometry->pages.push_back(std::move(page));
        return uint32_t(geometry->pages.size()-1);
    };
    build(build,std::move(weldedIndices),0);
    if(geometry->pages.size()<3) return false;

    // A complete coarse fallback is immediately available. Finer pages are
    // copied to device-local resources only on demand during rendering.
    auto& root=geometry->pages.back();
    root.buffers[0]=CreateStructuredBuffer(UINT(root.vertices.size()),sizeof(Vertex),root.vertices.data());
    root.buffers[1]=CreateStructuredBuffer(UINT(root.indices.size()),sizeof(uint32_t),root.indices.data());
    root.buffers[2]=CreateStructuredBuffer(UINT(root.clusters.size()),sizeof(Meshlet),root.clusters.data());
    if(!root.buffers[0] || !root.buffers[1] || !root.buffers[2]) return false;
    root.ready=true;
    CacheGeometryPages(*geometry);
    if(!m_megaGeometryAvailable) std::vector<Vertex>().swap(root.vertices);
    // Root index/cluster data stays available for assembling mixed cuts.
    model.streamedGeometry=std::move(geometry);
    model.numLODs=1;
    ActivateGeometryPage(model,UINT(model.streamedGeometry->pages.size()-1));
    return true;
}

void Renderer::ActivateGeometryPage(RenderDynamicModel& model,uint32_t level) {
    auto& page=model.streamedGeometry->pages[level];
    if (!page.ready) return;
    if (model.vertexBuffer != page.buffers[0]) {
        RetireMegaGeometry(model);
        if(model.blas) m_retiredResources.push_back(model.blas);
        if(model.blasScratch) m_retiredResources.push_back(model.blasScratch);
        model.blas.Reset();
        model.blasScratch.Reset();
        model.vertexBuffer=page.buffers[0];
        model.indexBuffer=page.buffers[1];
        model.meshletBuffer=page.buffers[2];
        model.vertexBufferView={model.vertexBuffer->GetGPUVirtualAddress(),
            UINT(page.sizes[0]),sizeof(Vertex)};
        model.indexBufferView={model.indexBuffer->GetGPUVirtualAddress(),
            UINT(page.sizes[1]),DXGI_FORMAT_R32_UINT};
        model.indexCount=UINT(page.sizes[1]/sizeof(uint32_t));
        model.meshletCount=UINT(page.sizes[2]/sizeof(Meshlet));
        model.activeLOD=0;
        model.activeGeometryPages={level};
        // A LOD change keeps the surface within the chosen pixel error. Temporal
        // history stays valid; resetting it here caused flicker while moving.
    }
    page.lastUsed=m_frameCounter;
}

bool Renderer::ActivateGeometryCut(RenderDynamicModel& model,const std::vector<uint32_t>& cut) {
    if(cut==model.activeGeometryPages) return true;
    auto& pages=model.streamedGeometry->pages;
    if(cut.size()==1) {
        for(const auto& resource:{model.vertexBuffer,model.indexBuffer,model.meshletBuffer})
            if(resource) m_retiredResources.push_back(resource);
        ActivateGeometryPage(model,cut.front());
        return true;
    }
    uint64_t vertexBytes=0,indexCount=0,clusterCount=0;
    for(uint32_t node:cut) {
        const auto& page=pages[node];
        if(!page.ready || page.indices.size()!=page.sizes[1]/sizeof(uint32_t) ||
            page.clusters.size()!=page.sizes[2]/sizeof(Meshlet)) return false;
        vertexBytes+=page.sizes[0];indexCount+=page.indices.size();clusterCount+=page.clusters.size();
    }
    if(vertexBytes>UINT_MAX || indexCount>UINT_MAX/sizeof(uint32_t) || clusterCount>UINT_MAX) return false;
    std::vector<uint32_t> indices;indices.reserve(size_t(indexCount));
    std::vector<Meshlet> clusters;clusters.reserve(size_t(clusterCount));
    uint32_t base=0;
    for(uint32_t node:cut) {
        const auto& page=pages[node];
        for(uint32_t index:page.indices) indices.push_back(base+index);
        for(auto cluster:page.clusters) {
            for(uint32_t i=0;i<cluster.VertexCount;++i) cluster.LocalVertices[i]+=base;
            clusters.push_back(cluster);
        }
        base+=uint32_t(page.sizes[0]/sizeof(Vertex));
    }
    auto vertices=CreateBuffer(vertexBytes,D3D12_RESOURCE_FLAG_NONE,D3D12_RESOURCE_STATE_COPY_DEST,m_heapPropsDefault);
    auto indexBuffer=CreateStructuredBuffer(UINT(indices.size()),sizeof(uint32_t),indices.data());
    auto clusterBuffer=CreateStructuredBuffer(UINT(clusters.size()),sizeof(Meshlet),clusters.data());
    if(!vertices || !indexBuffer || !clusterBuffer) return false;
    uint64_t offset=0;
    for(uint32_t node:cut) {
        const auto& page=pages[node];
        m_commandList->CopyBufferRegion(vertices.Get(),offset,page.buffers[0].Get(),0,page.sizes[0]);
        offset+=page.sizes[0];
    }
    auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(vertices.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_GENERIC_READ);
    m_commandList->ResourceBarrier(1,&barrier);
    for(const auto& resource:{model.vertexBuffer,model.indexBuffer,model.meshletBuffer,model.blas,model.blasScratch})
        if(resource) m_retiredResources.push_back(resource);
    RetireMegaGeometry(model);
    model.blas.Reset();model.blasScratch.Reset();
    model.vertexBuffer=std::move(vertices);
    model.indexBuffer=std::move(indexBuffer);
    model.meshletBuffer=std::move(clusterBuffer);
    model.vertexBufferView={model.vertexBuffer->GetGPUVirtualAddress(),UINT(vertexBytes),sizeof(Vertex)};
    model.indexBufferView={model.indexBuffer->GetGPUVirtualAddress(),UINT(indexCount*sizeof(uint32_t)),DXGI_FORMAT_R32_UINT};
    model.indexCount=UINT(indexCount);
    model.meshletCount=UINT(clusterCount);
    model.activeGeometryPages=cut;
    return true;
}

bool Renderer::UploadGeometryPage(EngineRender::GeometryPage& page,uint64_t& budget) {
    if(page.ready) return true;
    if(page.readFailed) return false;
    const void* data[]={page.vertices.data(),page.indices.data(),page.clusters.data()};
    const auto& sizes=page.sizes;
    for(unsigned i=0;i<3;++i) {
        if(page.uploaded[i]==sizes[i]) continue;
        if(!budget) return false;
        uint32_t bytes=uint32_t((std::min)(budget,sizes[i]-page.uploaded[i]));
        std::vector<uint8_t> diskBytes;
        const uint8_t* source=nullptr;
        if(page.cache) {
            if(!page.pendingRead.valid()) {
                if(m_geometryReadsInFlight>=4) return false;
                bytes=(std::min)(bytes,2u*1024*1024);
                const auto cache=page.cache;
                const uint64_t offset=page.offsets[i]+page.uploaded[i];
                try {
                    page.pendingRead=std::async(std::launch::async,[cache,offset,bytes] {
                        std::vector<uint8_t> result(bytes);
                        std::lock_guard lock(cache->mutex);
                        LARGE_INTEGER position;position.QuadPart=offset;
                        DWORD actual=0;
                        if(!SetFilePointerEx(cache->handle,position,nullptr,FILE_BEGIN) ||
                            !ReadFile(cache->handle,result.data(),bytes,&actual,nullptr) || actual!=bytes)
                            result.clear();
                        return result;
                    });
                    ++m_geometryReadsInFlight;
                } catch(const std::exception&) { page.readFailed=true; }
                return false;
            }
            if(page.pendingRead.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
                return false;
            // Each request is limited to 2 MiB. Wait until this frame has
            // sufficient upload bandwidth before consuming its completed read.
            if(budget<(std::min)(sizes[i]-page.uploaded[i],2ull*1024*1024)) return false;
            try { diskBytes=page.pendingRead.get(); }
            catch(const std::exception&) { diskBytes.clear(); }
            --m_geometryReadsInFlight;
            if(diskBytes.empty()) {
                page.readFailed=true;
                LOG("Geometry cache read failed; retaining coarse fallback");
                return false;
            }
            bytes=uint32_t(diskBytes.size());
            source=diskBytes.data();
        } else source=static_cast<const uint8_t*>(data[i])+page.uploaded[i];
        if(page.cache && i==0 && m_megaGeometryAvailable) {
            if(page.vertices.empty()) page.vertices.resize(sizes[0]/sizeof(Vertex));
            memcpy(reinterpret_cast<uint8_t*>(page.vertices.data())+page.uploaded[i],source,bytes);
        }
        if(page.cache && i==1) {
            if(page.indices.empty()) page.indices.resize(sizes[1]/sizeof(uint32_t));
            memcpy(reinterpret_cast<uint8_t*>(page.indices.data())+page.uploaded[i],source,bytes);
        }
        if(page.cache && i==2) {
            if(page.clusters.empty()) page.clusters.resize(sizes[2]/sizeof(Meshlet));
            memcpy(reinterpret_cast<uint8_t*>(page.clusters.data())+page.uploaded[i],source,bytes);
        }
        if(!page.buffers[i]) {
            page.buffers[i]=CreateBuffer(sizes[i],D3D12_RESOURCE_FLAG_NONE,
                D3D12_RESOURCE_STATE_COPY_DEST,m_heapPropsDefault);
            if(!page.buffers[i]) return false;
        }
        auto staging=CreateStructuredBuffer(bytes,1,source);
        if(!staging) return false;
        m_commandList->CopyBufferRegion(page.buffers[i].Get(),page.uploaded[i],staging.Get(),0,bytes);
        m_retiredResources.push_back(staging);
        page.uploaded[i]+=bytes;
        budget-=bytes;
        m_geometryUploadedBytes+=bytes;
    }
    for(auto& buffer:page.buffers) {
        auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(buffer.Get(),
            D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_GENERIC_READ);
        m_commandList->ResourceBarrier(1,&barrier);
    }
    page.ready=true;
    return true;
}

void Renderer::UpdateGeometryStreaming(const XMFLOAT3& eye) {
    m_geometryUploadedBytes=0;
    m_geometryActiveMeshes=0;
    m_geometryActiveTriangles=0;
    m_geometryResidentBytes=0;
    m_megaGeometryResidentBytes=0;
    uint64_t uploadBudget=8ull*1024*1024;
    m_geometryReadsInFlight=0;
    const uint64_t limit=uint64_t(m_geometryBudgetMB)*1024*1024;
    uint64_t reservedBytes=0;
    bool cachePressure=false;
    std::unordered_set<EngineRender::StreamedGeometry*> counted;
    for(auto& model:m_dynamicModels) {
        if(!model.streamedGeometry || !counted.insert(model.streamedGeometry.get()).second) continue;
        for(auto& page:model.streamedGeometry->pages) {
            if(page.pendingRead.valid()) ++m_geometryReadsInFlight;
            if(page.pendingRead.valid() || page.buffers[0]) reservedBytes+=page.Bytes();
            for(const auto& buffer:{page.megaClasStorage,page.megaClasAddresses})
                if(buffer) reservedBytes+=buffer->GetDesc().Width;
        }
    }
    for(const auto& model:m_dynamicModels)
        if(model.streamedGeometry && model.activeGeometryPages.size()>1)
            for(const auto& buffer:{model.vertexBuffer,model.indexBuffer,model.meshletBuffer})
                if(buffer) reservedBytes+=buffer->GetDesc().Width;
    const float projectionScale=float(m_renderHeight)/(2.f*std::tan(XMConvertToRadians(m_fov)*.5f));
    m_geometryActiveNodes=0;
    m_geometryActiveLeaves=0;
    struct Request { RenderDynamicModel* model; float distance; };
    std::vector<Request> requests;
    for(auto& model:m_dynamicModels) {
        if(!model.streamedGeometry) continue;
        auto& pages=model.streamedGeometry->pages;
        const uint32_t root=UINT(pages.size()-1);
        if(!m_hlodVisibility.Visible(model.visible,model.hlod)) {
            ActivateGeometryCut(model,{root});
            continue;
        }
        const float x=model.position.x-eye.x,y=model.position.y-eye.y,z=model.position.z-eye.z;
        requests.push_back({&model,x*x+y*y+z*z});
    }
    std::stable_sort(requests.begin(),requests.end(),[](const Request& a,const Request& b){return a.distance<b.distance;});
    for(const auto& request:requests) {
        auto& model=*request.model;
        auto& pages=model.streamedGeometry->pages;
        const auto transform=XMMatrixScaling(model.scale.x,model.scale.y,model.scale.z)*
            XMMatrixRotationRollPitchYaw(XMConvertToRadians(model.rotation.x),
                XMConvertToRadians(model.rotation.y),XMConvertToRadians(model.rotation.z))*
            XMMatrixTranslation(model.position.x,model.position.y,model.position.z);
        const float scale=(std::max)({std::abs(model.scale.x),std::abs(model.scale.y),std::abs(model.scale.z)});
        auto distance=[&](const EngineRender::GeometryPage& page) {
            XMFLOAT3 center;
            XMStoreFloat3(&center,XMVector3TransformCoord(XMLoadFloat3(&page.center),transform));
            const float x=center.x-eye.x,y=center.y-eye.y,z=center.z-eye.z;
            return (std::max)(.01f,std::sqrt(x*x+y*y+z*z)-page.radius*scale);
        };
        const bool fullQuality=!m_virtualGeometryEnabled || model.material.tessellation.enabled;
        auto requestPage=[&](uint32_t node) {
            auto& page=pages[node];
            page.lastUsed=m_frameCounter;
            if(!page.buffers[0] && !page.pendingRead.valid() && !page.readFailed) {
                if(!fullQuality && reservedBytes+page.Bytes()>limit) { cachePressure=true;return false; }
                reservedBytes+=page.Bytes();
            }
            return UploadGeometryPage(page,uploadBudget);
        };
        const std::unordered_set<uint32_t> previouslySelected(model.activeGeometryPages.begin(),model.activeGeometryPages.end());
        std::vector<uint32_t> cut;
        auto visit=[&](auto&& self,uint32_t node)->void {
            auto& page=pages[node];
            page.lastUsed=m_frameCounter;
            const bool wasSelected=previouslySelected.contains(node);
            const float threshold=m_geometryErrorPixels*(wasSelected?1.15f:.85f);
            const bool refine=!page.IsLeaf() && (fullQuality || page.error*scale*projectionScale/distance(page)>threshold);
            if(refine) {
                // Refine only when both children are resident; a parent
                // covers the complete region until the replacement is ready.
                uint32_t first=page.left,second=page.right;
                if(distance(pages[second])<distance(pages[first])) std::swap(first,second);
                const bool firstReady=requestPage(first);
                const bool secondReady=requestPage(second);
                if(firstReady && secondReady) { self(self,page.left);self(self,page.right);return; }
            }
            cut.push_back(node);
        };
        visit(visit,UINT(pages.size()-1));
        ActivateGeometryCut(model,cut);
        for(uint32_t node:model.activeGeometryPages) {
            pages[node].lastUsed=m_frameCounter;
            if(pages[node].IsLeaf()) ++m_geometryActiveLeaves;
        }
        ++m_geometryActiveMeshes;
        m_geometryActiveNodes+=UINT(model.activeGeometryPages.size());
        m_geometryActiveTriangles+=model.indexCount/3;
    }

    // Evict old non-root pages. Existing command lists keep references until
    // the renderer's frame fence completes. Pages used by another instance
    // in this frame have been marked above and cannot be evicted.
    std::unordered_set<EngineRender::StreamedGeometry*> visited;
    std::vector<EngineRender::GeometryPage*> candidates;
    for(auto& model:m_dynamicModels) {
        if(!model.streamedGeometry || !visited.insert(model.streamedGeometry.get()).second) continue;
        auto& pages=model.streamedGeometry->pages;
        for(size_t i=0;i<pages.size();++i) {
            auto& page=pages[i];
            for(const auto& buffer:page.buffers)
                if(buffer) m_geometryResidentBytes+=buffer->GetDesc().Width;
            for(const auto& buffer:{page.megaClasStorage,page.megaClasAddresses})
                if(buffer) {
                    m_geometryResidentBytes+=buffer->GetDesc().Width;
                    m_megaGeometryResidentBytes+=buffer->GetDesc().Width;
                }
            if(i+1<pages.size() && page.lastUsed!=m_frameCounter) {
                if(page.pendingRead.valid() &&
                    page.pendingRead.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
                    try { page.pendingRead.get(); } catch(const std::exception&) {}
                    --m_geometryReadsInFlight;
                }
                if(page.buffers[0]) candidates.push_back(&page);
            }
        }
    }
    for(const auto& model:m_dynamicModels)
        if(model.streamedGeometry && model.activeGeometryPages.size()>1)
            for(const auto& buffer:{model.vertexBuffer,model.indexBuffer,model.meshletBuffer})
                if(buffer) m_geometryResidentBytes+=buffer->GetDesc().Width;
    std::sort(candidates.begin(),candidates.end(),[](const auto* a,const auto* b){
        return a->lastUsed<b->lastUsed;
    });
    for(auto* page:candidates) {
        if(!cachePressure && m_geometryResidentBytes<=limit && m_frameCounter-page->lastUsed<120) continue;
        if(page->pendingRead.valid()) {
            if(page->pendingRead.wait_for(std::chrono::seconds(0))!=std::future_status::ready) continue;
            try { page->pendingRead.get(); } catch(const std::exception&) {}
        }
        for(auto& buffer:page->buffers) {
            if(!buffer) continue;
            m_geometryResidentBytes-=buffer->GetDesc().Width;
            m_retiredResources.push_back(buffer);
            buffer.Reset();
        }
        for(auto* buffer:{std::addressof(page->megaClasStorage),std::addressof(page->megaClasAddresses)})
            if(*buffer) {
                const auto bytes=(*buffer)->GetDesc().Width;
                m_geometryResidentBytes-=bytes;
                m_megaGeometryResidentBytes-=bytes;
                m_retiredResources.push_back(*buffer);
                buffer->Reset();
            }
        page->uploaded={};
        page->ready=false;
        if(page->cache) {
            std::vector<Vertex>().swap(page->vertices);
            std::vector<uint32_t>().swap(page->indices);
            std::vector<Meshlet>().swap(page->clusters);
        }
    }
}
