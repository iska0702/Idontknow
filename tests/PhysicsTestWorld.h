#pragma once
// PhysicsSystem with only a scene and a material, for tests that do not link the engine.
#include "Physics/PhysicsSystem.h"
using namespace physx;
namespace EnginePhysics {
PhysicsSystem& PhysicsSystem::Get(){static PhysicsSystem value;return value;}
PhysicsSystem::PhysicsSystem()=default;
PhysicsSystem::~PhysicsSystem(){Shutdown();}
void PhysicsSystem::ReleaseGrabbedBody(const PxRigidActor*){}
// Same contact flags as SimulationFilter in PhysicsSystem.cpp: CCD behaves as in the engine.
static PxFilterFlags TestFilter(PxFilterObjectAttributes attributes0, PxFilterData data0, PxFilterObjectAttributes attributes1,
    PxFilterData data1, PxPairFlags& flags, const void* constants, PxU32 size) {
    const auto result = PxDefaultSimulationFilterShader(attributes0, data0, attributes1, data1, flags, constants, size);
    flags |= PxPairFlag::eDETECT_CCD_CONTACT;
    return result;
}
bool PhysicsSystem::Initialize(Renderer*){
    m_foundation=PxCreateFoundation(PX_PHYSICS_VERSION,m_allocator,m_errorCallback);
    if(!m_foundation)return false;
    m_physics=PxCreatePhysics(PX_PHYSICS_VERSION,*m_foundation,PxTolerancesScale());
    if(!m_physics)return false;
    PxInitExtensions(*m_physics,nullptr);
    m_dispatcher=PxDefaultCpuDispatcherCreate(1);
    PxSceneDesc desc(m_physics->getTolerancesScale());desc.gravity={0,-9.81f,0};desc.cpuDispatcher=m_dispatcher;desc.filterShader=TestFilter;desc.flags|=PxSceneFlag::eENABLE_CCD;
    m_scene=m_physics->createScene(desc);m_defaultMaterial=m_physics->createMaterial(.5f,.5f,.1f);
    return m_scene&&m_defaultMaterial;
}
void PhysicsSystem::Shutdown(){if(m_defaultMaterial){m_defaultMaterial->release();m_defaultMaterial=nullptr;}if(m_scene){m_scene->release();m_scene=nullptr;}if(m_dispatcher){m_dispatcher->release();m_dispatcher=nullptr;}if(m_physics){PxCloseExtensions();m_physics->release();m_physics=nullptr;}if(m_foundation){m_foundation->release();m_foundation=nullptr;}}
}
