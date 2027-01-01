#include "Physics/Ragdoll.h"
#include "PhysicsTestWorld.h"
#include <iostream>
namespace EngineAnim {
void OzzSkeleton::SetJoints(std::vector<OzzJoint> joints){m_joints=std::move(joints);}
}
int main(){
    using namespace EngineAnim;using namespace DirectX;
    auto& physics=EnginePhysics::PhysicsSystem::Get();if(!physics.Initialize(nullptr))return 1;
    OzzSkeleton skeleton;std::vector<OzzJoint> bones(5);std::vector<Matrix4x4> pose;
    HumanoidBoneMapping mapping;
    for(int i=0;i<5;++i){bones[i].parentIndex=i-1;pose.emplace_back(XMMatrixTranslation(0,2+i*.25f,0));mapping.SetMapping(static_cast<HumanoidBone>(int(HumanoidBone::Hips)+i),i);}
    skeleton.SetJoints(bones);Ragdoll doll;
    auto* floor=PxCreatePlane(*physics.GetPhysics(),PxPlane(0,1,0,0),*physics.GetDefaultMaterial());
    if(!floor)return 12;physics.GetScene()->addActor(*floor);
    if(!doll.Start(skeleton,mapping,pose,XMMatrixIdentity())){std::cerr<<doll.status;return 2;}
    PxActor* actors[8]{};auto count=physics.GetScene()->getActors(PxActorTypeFlag::eRIGID_DYNAMIC,actors,8);
    if(count!=5)return 3;
    float mass=0;for(unsigned i=0;i<count;++i)mass+=static_cast<PxRigidDynamic*>(actors[i])->getMass();
    if(std::abs(mass-70.f)>.01f)return 4;
    doll.Impulse({0,70,0});
    for(int i=0;i<60;++i){physics.GetScene()->simulate(1.f/60);physics.GetScene()->fetchResults(true);}
    auto result=doll.Pose();if(result.size()!=5)return 5;
    for(const auto& matrix:result)for(auto& row:matrix.m)for(float value:row)if(!std::isfinite(value))return 6;
    if(result[0].m[3][1]>=pose[0].m[3][1]-.5f)return 7;
    for(int i=0;i<120;++i){physics.GetScene()->simulate(1.f/60);physics.GetScene()->fetchResults(true);}
    for(auto& matrix:doll.Pose())if(matrix.m[3][1]<.02f)return 13;
    doll.Reset();if(physics.GetScene()->getNbActors(PxActorTypeFlag::eRIGID_DYNAMIC)!=0)return 8;
    if(!doll.Start(skeleton,mapping,pose,XMMatrixScaling(2,2,2)*XMMatrixRotationY(.7f)*XMMatrixTranslation(10,3,-4)))return 10;
    auto transformed=doll.Pose();
    for(size_t i=0;i<pose.size();++i)for(int r=0;r<4;++r)for(int c=0;c<4;++c)if(std::abs(transformed[i].m[r][c]-pose[i].m[r][c])>.0001f)return 11;
    EnginePhysics::RagdollSettings custom;custom.useProjectDefaults=false;custom.mass=125;custom.radius=.12f;custom.gravity=false;custom.ccd=false;custom.angularDamping=2;custom.linearDamping=1;
    doll.ApplySettings(custom);mass=0;
    count=physics.GetScene()->getActors(PxActorTypeFlag::eRIGID_DYNAMIC,actors,8);
    for(unsigned i=0;i<count;++i){auto* actor=static_cast<PxRigidDynamic*>(actors[i]);mass+=actor->getMass();if(!(actor->getActorFlags()&PxActorFlag::eDISABLE_GRAVITY)||actor->getLinearDamping()!=1||actor->getAngularDamping()!=2||(actor->getRigidBodyFlags()&PxRigidBodyFlag::eENABLE_SPECULATIVE_CCD))return 18;}
    if(std::abs(mass-125)>.01f)return 19;
    doll.ownerModelId=42;Ragdoll::ResetOwner(43);if(!doll.Active()||!Ragdoll::Owns(42)||Ragdoll::Owns(43))return 14;
    Ragdoll::ResetOwner(42);if(doll.Active()||Ragdoll::Owns(42))return 15;
    if(!doll.Start(skeleton,mapping,pose,XMMatrixIdentity()))return 16;
    Ragdoll::ResetAll();if(doll.Active()||physics.GetScene()->getNbActors(PxActorTypeFlag::eRIGID_DYNAMIC)!=0)return 17;
    HumanoidBoneMapping empty;if(doll.Start(skeleton,empty,pose,XMMatrixIdentity()))return 9;
    HumanoidBoneMapping activeMapping;
    const HumanoidBone activeBones[]{HumanoidBone::Hips, HumanoidBone::Head, HumanoidBone::LeftFoot,
        HumanoidBone::RightFoot, HumanoidBone::LeftHand};
    const std::vector<Matrix4x4> activePose{Matrix4x4(XMMatrixTranslation(0,.9f,0)),
        Matrix4x4(XMMatrixTranslation(0,1.35f,0)), Matrix4x4(XMMatrixTranslation(-.2f,.08f,0)),
        Matrix4x4(XMMatrixTranslation(.2f,.08f,0)), Matrix4x4(XMMatrixTranslation(-.4f,1.f,0))};
    for (int i=0;i<5;++i) activeMapping.SetMapping(activeBones[i],i);
    EnginePhysics::RagdollSettings activeSettings;
    activeSettings.activeRagdoll=true;
    if(!doll.Start(skeleton,activeMapping,activePose,XMMatrixIdentity(),activeSettings))return 20;
    Ragdoll::StepAll(1.f/60);
    if(std::string(doll.ResponseName())!="Balancing")return 21;
    doll.Impulse({100,0,0});
    Ragdoll::StepAll(1.f/60);
    if(std::string(doll.ResponseName())!="Bracing")return 22;
    for(int i=0;i<120;++i) {
        Ragdoll::StepAll(1.f/60);
        physics.GetScene()->simulate(1.f/60);
        physics.GetScene()->fetchResults(true);
    }
    for(const auto& matrix:doll.Pose())for(const auto& row:matrix.m)for(float value:row)if(!std::isfinite(value))return 23;
    activeSettings.activeRagdoll=false;
    doll.ApplySettings(activeSettings);
    Ragdoll::StepAll(1.f/60);
    if(std::string(doll.ResponseName())!="Passive")return 24;
    doll.Reset();
    activeSettings.activeRagdoll=true;
    activeSettings.muscleStrength=1.4f;
    std::stringstream document;
    EnginePhysics::WriteRagdoll(document,activeSettings);
    std::string tag;
    document>>tag;
    EnginePhysics::RagdollSettings restored;
    if(!EnginePhysics::ReadRagdoll(tag,document,restored)||!restored.activeRagdoll||
        std::abs(restored.muscleStrength-1.4f)>.001f)return 25;
    std::istringstream legacy("1 70 .08 .5 .1 45 1 1");
    if(!EnginePhysics::ReadRagdoll("RAGDOLL_SETTINGS",legacy,restored)||restored.activeRagdoll)return 26;
    if(!doll.Start(skeleton,activeMapping,activePose,XMMatrixTranslation(0,4,0),activeSettings))return 27;
    Ragdoll::StepAll(1.f/60);
    if(std::string(doll.ResponseName())!="Limp")return 28;
    doll.Reset();
    {
        // Upright body with every simulated bone: weight by body part and colliders along the bones.
        struct Bone { HumanoidBone bone; int parent; float x, y, z; };
        const Bone human[]{{HumanoidBone::Hips,-1,0,.98f,0},{HumanoidBone::Spine,0,0,1.15f,0},{HumanoidBone::Chest,1,0,1.3f,0},
            {HumanoidBone::Neck,2,0,1.49f,0},{HumanoidBone::Head,3,0,1.58f,0},
            {HumanoidBone::LeftUpperArm,2,.18f,1.44f,0},{HumanoidBone::LeftLowerArm,5,.25f,1.16f,0},{HumanoidBone::LeftHand,6,.31f,.91f,0},
            {HumanoidBone::RightUpperArm,2,-.18f,1.44f,0},{HumanoidBone::RightLowerArm,8,-.25f,1.16f,0},{HumanoidBone::RightHand,9,-.31f,.91f,0},
            {HumanoidBone::LeftUpperLeg,0,.09f,.94f,0},{HumanoidBone::LeftLowerLeg,11,.09f,.51f,0},{HumanoidBone::LeftFoot,12,.1f,.09f,0},
            {HumanoidBone::RightUpperLeg,0,-.09f,.94f,0},{HumanoidBone::RightLowerLeg,14,-.09f,.51f,0},{HumanoidBone::RightFoot,15,-.1f,.09f,0},
            {HumanoidBone::None,4,0,1.79f,0}};
        OzzSkeleton body;std::vector<OzzJoint> joints;std::vector<Matrix4x4> standing;HumanoidBoneMapping humanMapping;
        for(const auto& item:human){
            OzzJoint joint;joint.parentIndex=int16_t(item.parent);joints.push_back(joint);
            if(item.bone!=HumanoidBone::None)humanMapping.SetMapping(item.bone,int(standing.size()));
            standing.emplace_back(XMMatrixTranslation(item.x,item.y,item.z));
        }
        body.SetJoints(joints);
        auto settings=EnginePhysics::RagdollSettings::TestSkeleton();
        settings.mass=90;
        if(!doll.Start(body,humanMapping,standing,XMMatrixTranslation(.2f,.5f,0),settings)||doll.BodyCount()!=17)return 29;
        auto same=[](float a,float b){return std::abs(a-b)<.02f;};
        const auto arms=2*(doll.BoneMass(HumanoidBone::LeftUpperArm)+doll.BoneMass(HumanoidBone::LeftLowerArm)+doll.BoneMass(HumanoidBone::LeftHand));
        const auto headMass=doll.BoneMass(HumanoidBone::Neck)+doll.BoneMass(HumanoidBone::Head);
        if(!same(doll.TotalMass(),90)||!same(arms,9)||!same(headMass,7.2f))return 30;
        if(!same(doll.BoneMass(HumanoidBone::LeftFoot),doll.BoneMass(HumanoidBone::RightFoot)))return 31;
        settings.headShare=50;settings.torsoShare=settings.armsShare=settings.legsShare=50;settings.restitution=0;
        doll.ApplySettings(settings);
        if(!same(doll.TotalMass(),90)||!same(doll.BoneMass(HumanoidBone::Neck)+doll.BoneMass(HumanoidBone::Head),22.5f))return 32;
        doll.ApplySettings(EnginePhysics::RagdollSettings::TestSkeleton());
        for(int i=0;i<480;++i){physics.GetScene()->simulate(1.f/60);physics.GetScene()->fetchResults(true);}
        float highest=-10;
        for(const auto& matrix:doll.Pose()){
            for(const auto& row:matrix.m)for(float value:row)if(!std::isfinite(value))return 33;
            const float y=matrix.m[3][1]+.5f;highest=(std::max)(highest,y);
            if(y<-.02f)return 34;
        }
        if(highest>.8f||doll.Speed()>.2f){std::cerr<<"highest "<<highest<<" speed "<<doll.Speed()<<'\n';return 35;}
        doll.Reset();
        if(physics.GetPhysics()->getNbAggregates()!=0||physics.GetPhysics()->getNbMaterials()!=1)return 36;

        std::stringstream saved;std::string savedTag;
        settings.friction=.9f;settings.restitution=.6f;settings.armsShare=12;
        EnginePhysics::WriteRagdoll(saved,settings);saved>>savedTag;
        EnginePhysics::RagdollSettings loaded;
        if(!EnginePhysics::ReadRagdoll(savedTag,saved,loaded)||!loaded.boneCapsules||!loaded.massByPart||
            loaded.mass!=90||!same(loaded.friction,.9f)||!same(loaded.restitution,.6f)||!same(loaded.armsShare,12))return 37;
        std::istringstream previous("0 70 .08 .5 .1 45 1 1 1 1.4 .45 3");
        if(!EnginePhysics::ReadRagdoll("RAGDOLL_SETTINGS",previous,loaded)||!loaded.activeRagdoll||
            loaded.boneCapsules||loaded.massByPart||!same(loaded.friction,.5f))return 38;
    }
    floor->release();
    std::cout<<"Ragdoll: passive fall, balance, bracing, limp, body part weights, bone colliders, settings compatibility and cleanup passed\n";
}
