#pragma once
#if defined(_WIN32)
#include "PhysicsSystem.h"
#include "Animation/BoneClassifierAI.h"
#include "Core/Project.h"
#include <map>
#include "RagdollSettings.h"
namespace EngineAnim {
class Ragdoll {
public:
    ~Ragdoll(){Reset();instances.erase(std::remove(instances.begin(),instances.end(),this),instances.end());}
    Ragdoll(){instances.push_back(this);}
    static void ResetAll(){for(auto* instance:instances)instance->Reset();}
    static void ResetOwner(uint32_t modelId){for(auto* instance:instances)if(instance->ownerModelId==modelId)instance->Reset();}
    // The model is simulated bone by bone and must not get its usual collider back.
    static bool Owns(uint32_t modelId){return std::any_of(instances.begin(),instances.end(),[&](const auto* instance){return instance->Active()&&instance->ownerModelId==modelId;});}
    static void StepAll(float dt) { for (auto* instance : instances) if (instance->Active()) instance->Step(dt); }
    Ragdoll(const Ragdoll&)=delete;
    Ragdoll& operator=(const Ragdoll&)=delete;
    bool Active() const{return !bodies.empty();}
    void Reset(){
        for(auto* joint:joints)joint->release();
        joints.clear();
        for(auto& body:bodies){EnginePhysics::PhysicsSystem::Get().ReleaseGrabbedBody(body.actor);body.actor->release();}
        bodies.clear();
        if(aggregate){aggregate->release();aggregate=nullptr;}
        if(material){material->release();material=nullptr;}
        hips = head = leftFoot = rightFoot = leftHand = rightHand = nullptr;
        braceRemaining = stunRemaining = 0.f;
        previousVelocity = physx::PxVec3(0.f);
        appliedStrength = -1.f;
        response = Response::Passive;
        ownerModelId=0;status="Ragdoll stopped";
    }
    static EnginePhysics::RagdollSettings EffectiveSettings(EnginePhysics::RagdollSettings settings){
        if(settings.useProjectDefaults){auto t=EngineProject::active?EngineProject::current.tuning:EngineProject::ProjectTuning{};settings.mass=t.ragdollMass;settings.radius=t.ragdollRadius;settings.angularDamping=t.ragdollDamping;settings.jointLimit=t.ragdollLimit;}
        settings.Sanitize();return settings;
    }
    void ApplySettings(EnginePhysics::RagdollSettings settings){
        settings=EffectiveSettings(settings);
        // The collider type decides whether the bodies share an aggregate: it changes on the next start.
        if(Active())settings.boneCapsules=config.boneCapsules;
        config = settings;
        if(!Active())return;
        material->setStaticFriction(settings.friction);material->setDynamicFriction(settings.friction);material->setRestitution(settings.restitution);
        AttachShapes();
        for(auto& body:bodies){
            body.actor->setLinearDamping(settings.linearDamping);body.actor->setAngularDamping(settings.angularDamping);
            body.actor->setActorFlag(physx::PxActorFlag::eDISABLE_GRAVITY,!settings.gravity);
            body.actor->setRigidBodyFlag(ContinuousCollision,settings.ccd);body.actor->wakeUp();
        }
        float limit=settings.jointLimit*physx::PxPi/180.f;
        for(auto* joint:joints){joint->setSwingLimit(physx::PxJointLimitCone(limit,limit));joint->setTwistLimit(physx::PxJointAngularLimitPair(-limit,limit));}
    }
    bool Start(const OzzSkeleton& skeleton,const HumanoidBoneMapping& mapping,const std::vector<Matrix4x4>& pose,DirectX::FXMMATRIX world,const EnginePhysics::RagdollSettings& settings={}){
        using namespace physx;using namespace DirectX;
        Reset();status.clear();
        auto& system=EnginePhysics::PhysicsSystem::Get();auto* physics=system.GetPhysics();auto* scene=system.GetScene();
        if(!physics||!scene||pose.size()!=size_t(skeleton.GetNumJoints())){status="Physics or skeleton pose unavailable";return false;}
        std::map<int,HumanoidBone> selected;
        for(auto [bone,index]:mapping.boneToJoint){if(bone>=HumanoidBone::Hips&&bone<=HumanoidBone::RightToes&&bone!=HumanoidBone::LeftEye&&bone!=HumanoidBone::RightEye&&bone!=HumanoidBone::Jaw&&index>=0&&index<skeleton.GetNumJoints())selected.try_emplace(index,bone);}
        if(selected.size()<5){status="Map at least five humanoid bones in Bone Mapping first";return false;}
        config=EffectiveSettings(settings);
        initialPose=pose;modelWorld=Matrix4x4(world);parents.clear();
        for(int i=0;i<skeleton.GetNumJoints();++i)parents.push_back(skeleton.GetParentIndex(i));
        auto translation=[&](int index){XMFLOAT3 p;XMStoreFloat3(&p,(pose[index].ToXM()*world).r[3]);return PxVec3(p.x,p.y,p.z);};
        material=physics->createMaterial(config.friction,config.friction,config.restitution);
        if(!material){Reset();status="Ragdoll body creation failed";return false;}
        if(config.boneCapsules){
            // Neighbouring capsules overlap at the joints, so the body must not collide with itself.
            const auto count=PxU32(selected.size());
            aggregate=physics->createAggregate(count,count*8,PxGetAggregateFilterHint(PxAggregateType::eGENERIC,false));
            if(!aggregate){Reset();status="Ragdoll body creation failed";return false;}
        }
        for(auto [index,bone]:selected){
            XMVECTOR scale,rotation,position;
            if(!XMMatrixDecompose(&scale,&rotation,&position,pose[index].ToXM()*world)){Reset();status="Invalid bone transform";return false;}
            XMFLOAT4 q;XMFLOAT3 p;XMStoreFloat4(&q,rotation);XMStoreFloat3(&p,position);
            PxTransform transform(PxVec3(p.x,p.y,p.z),PxQuat(q.x,q.y,q.z,q.w));
            auto* actor=physics->createRigidDynamic(transform);
            if(!actor){Reset();status="Ragdoll body creation failed";return false;}
            actor->setLinearDamping(config.linearDamping);actor->setAngularDamping(config.angularDamping);actor->setSolverIterationCounts(12,4);
            actor->setActorFlag(PxActorFlag::eDISABLE_GRAVITY,!config.gravity);
            actor->setRigidBodyFlag(ContinuousCollision,config.ccd);
            bodies.push_back({index,actor,transform,bone,{}});
        }
        for(auto& body:bodies){
            int parent=parents[body.bone];Body* ancestor=nullptr;
            while(parent>=0&&!ancestor){for(auto& candidate:bodies)if(candidate.bone==parent){ancestor=&candidate;break;}if(!ancestor)parent=parents[parent];}
            if(!ancestor)continue;
            ancestor->segments.push_back(ancestor->initial.transformInv(body.initial.p));
            PxTransform anchor(body.initial.p);
            auto* joint=PxD6JointCreate(*physics,ancestor->actor,ancestor->initial.getInverse()*anchor,body.actor,body.initial.getInverse()*anchor);
            if(!joint){Reset();status="Ragdoll joint creation failed";return false;}
            for(auto axis:{PxD6Axis::eTWIST,PxD6Axis::eSWING1,PxD6Axis::eSWING2})joint->setMotion(axis,PxD6Motion::eLIMITED);
            float limit=config.jointLimit*PxPi/180.f;
            joint->setSwingLimit(PxJointLimitCone(limit,limit));joint->setTwistLimit(PxJointAngularLimitPair(-limit,limit));
            joints.push_back(joint);
        }
        // Hands, toes and the head reach to their farthest unmapped joint (finger, toe or skull tip).
        for(auto& body:bodies){
            if(!body.segments.empty())continue;
            PxVec3 tip(0.f);
            for(int i=0;i<skeleton.GetNumJoints();++i){
                int parent=parents[i];
                while(parent>=0&&parent!=body.bone)parent=parents[parent];
                if(parent!=body.bone)continue;
                const auto local=body.initial.transformInv(translation(i));
                if(local.magnitudeSquared()>tip.magnitudeSquared())tip=local;
            }
            // The rounded end of the capsule stays inside the mesh.
            const float length=tip.magnitude(),reach=length-config.radius*Thickness(body.part);
            if(reach>0)body.segments.push_back(tip*(reach/length));
        }
        if(!AttachShapes()){Reset();status="Ragdoll body creation failed";return false;}
        for(auto& body:bodies)if(aggregate)aggregate->addActor(*body.actor);else scene->addActor(*body.actor);
        if(aggregate)scene->addAggregate(*aggregate);
        auto mappedBody = [&](HumanoidBone bone) -> Body* {
            const auto mapped = mapping.boneToJoint.find(bone);
            if (mapped == mapping.boneToJoint.end()) return nullptr;
            for (auto& body : bodies) if (body.bone == mapped->second) return &body;
            return nullptr;
        };
        hips = mappedBody(HumanoidBone::Hips);
        head = mappedBody(HumanoidBone::Head);
        leftFoot = mappedBody(HumanoidBone::LeftFoot);
        rightFoot = mappedBody(HumanoidBone::RightFoot);
        leftHand = mappedBody(HumanoidBone::LeftHand);
        rightHand = mappedBody(HumanoidBone::RightHand);
        status="Ragdoll active: "+std::to_string(bodies.size())+" bodies";return true;
    }
    void Impulse(const DirectX::XMFLOAT3& impulse){
        if (bodies.empty()) return;
        const physx::PxVec3 force(impulse.x, impulse.y, impulse.z);
        if (!force.isFinite()) return;
        for(auto& body:bodies)body.actor->addForce(force/float(bodies.size()),physx::PxForceMode::eIMPULSE);
        if (config.activeRagdoll && force.magnitudeSquared() > config.mass * config.mass * .01f)
            braceRemaining = config.braceTime;
    }
    const char* ResponseName() const {
        switch (response) {
        case Response::Balance: return "Balancing";
        case Response::Brace: return "Bracing";
        case Response::Limp: return "Limp";
        default: return "Passive";
        }
    }
    std::vector<Matrix4x4> Pose() const {
        using namespace DirectX;
        auto result=initialPose;auto world=modelWorld.ToXM();auto inverseWorld=XMMatrixInverse(nullptr,world);
        for(size_t i=0;i<result.size();++i){
            int ancestor=(int)i;const Body* body=nullptr;
            while(ancestor>=0&&!body){for(auto& candidate:bodies)if(candidate.bone==ancestor){body=&candidate;break;}if(!body)ancestor=parents[ancestor];}
            if(body){auto before=EnginePhysics::PxTransformToMatrix(body->initial,{1,1,1});auto after=EnginePhysics::PxTransformToMatrix(body->actor->getGlobalPose(),{1,1,1});result[i]=Matrix4x4(initialPose[i].ToXM()*world*XMMatrixInverse(nullptr,before)*after*inverseWorld);}
        }
        return result;
    }
    float TotalMass() const{float mass=0;for(const auto& body:bodies)mass+=body.actor->getMass();return mass;}
    int BodyCount() const{return int(bodies.size());}
    float BoneMass(HumanoidBone bone) const{for(const auto& body:bodies)if(body.part==bone)return body.actor->getMass();return 0;}
    float Speed() const{const auto* body=hips?hips:bodies.empty()?nullptr:&bodies.front();return body?body->actor->getLinearVelocity().magnitude():0;}
    std::string status;
    uint32_t ownerModelId=0;
    DirectX::XMFLOAT3 modelPosition{},modelRotation{},modelScale{1,1,1};
private:
    // Initialized before function-static engine systems; remains alive during their shutdown.
    static inline std::vector<Ragdoll*> instances;
    struct Body{int bone;physx::PxRigidDynamic* actor;physx::PxTransform initial;HumanoidBone part;std::vector<physx::PxVec3> segments;};
    // Sweep-based CCD moves each body on its own, which returned invalid poses for jointed
    // feet landing together. The speculative one is resolved in the solver with the joints.
    static constexpr auto ContinuousCollision=physx::PxRigidBodyFlag::eENABLE_SPECULATIVE_CCD;
    enum class Group { Head, Torso, Arms, Legs };
    static Group GroupOf(HumanoidBone bone){
        switch(GetHumanoidBoneInfo(bone).category){
        case BoneCategory::HeadFace: return Group::Head;
        case BoneCategory::LeftArm: case BoneCategory::RightArm: return Group::Arms;
        case BoneCategory::LeftLeg: case BoneCategory::RightLeg: return Group::Legs;
        default: return Group::Torso;
        }
    }
    // Share of the bone inside its body part, after average human segment masses.
    static float SegmentWeight(HumanoidBone bone){
        switch(bone){
        case HumanoidBone::Hips: return 12.f;
        case HumanoidBone::Neck: return 1.f;
        case HumanoidBone::Head: return 5.f;
        case HumanoidBone::LeftShoulder: case HumanoidBone::RightShoulder: return 1.f;
        case HumanoidBone::LeftUpperArm: case HumanoidBone::RightUpperArm: return 2.4f;
        case HumanoidBone::LeftLowerArm: case HumanoidBone::RightLowerArm: return 1.4f;
        case HumanoidBone::LeftHand: case HumanoidBone::RightHand: return .6f;
        case HumanoidBone::LeftUpperLeg: case HumanoidBone::RightUpperLeg: return 11.f;
        case HumanoidBone::LeftLowerLeg: case HumanoidBone::RightLowerLeg: return 4.5f;
        case HumanoidBone::LeftFoot: case HumanoidBone::RightFoot: return 1.2f;
        case HumanoidBone::LeftToes: case HumanoidBone::RightToes: return .4f;
        default: return 10.f;
        }
    }
    static float Thickness(HumanoidBone bone){
        switch(bone){
        case HumanoidBone::Head: return 1.4f;
        case HumanoidBone::Neck: return .8f;
        case HumanoidBone::LeftShoulder: case HumanoidBone::RightShoulder: return 1.3f; // With the shoulder blade
        case HumanoidBone::Spine1: case HumanoidBone::Spine2: case HumanoidBone::Chest: case HumanoidBone::UpperChest: return 1.8f;
        case HumanoidBone::LeftHand: case HumanoidBone::RightHand: return .5f;
        case HumanoidBone::LeftFoot: case HumanoidBone::RightFoot: case HumanoidBone::LeftToes: case HumanoidBone::RightToes: return .45f;
        default: break;
        }
        switch(GroupOf(bone)){case Group::Torso:return 1.5f;case Group::Arms:return .7f;default:return .8f;}
    }
    float MassOf(const Body& body) const {
        const float equal=config.mass/float(bodies.size());
        if(!config.massByPart)return equal;
        const float shares[]{config.headShare,config.torsoShare,config.armsShare,config.legsShare};
        float weights[4]{},total=0;
        for(const auto& other:bodies)weights[int(GroupOf(other.part))]+=SegmentWeight(other.part);
        for(int i=0;i<4;++i)if(weights[i]>0)total+=shares[i]; // Parts without bones give their share to the rest
        const int group=int(GroupOf(body.part));
        return config.mass*shares[group]/total*SegmentWeight(body.part)/weights[group];
    }
    bool AttachShapes(){
        using namespace physx;
        auto* physics=EnginePhysics::PhysicsSystem::Get().GetPhysics();
        bool complete=true;
        for(auto& body:bodies){
            while(body.actor->getNbShapes()){PxShape* old=nullptr;body.actor->getShapes(&old,1);body.actor->detachShape(*old,false);}
            auto attach=[&](const PxGeometry& geometry,const PxTransform& local){
                auto* shape=physics->createShape(geometry,*material,true);
                if(!shape){complete=false;return;}
                shape->setLocalPose(local);body.actor->attachShape(*shape);shape->release();
            };
            if(!config.boneCapsules)attach(PxSphereGeometry(config.radius),PxTransform(PxIdentity));
            else{
                const float radius=config.radius*Thickness(body.part);
                size_t used=0;
                for(const auto& end:body.segments){
                    const float length=end.magnitude();
                    if(length<.001f||used==8)continue;
                    attach(PxCapsuleGeometry(radius,length*.5f),PxTransform(end*.5f,PxShortestRotation(PxVec3(1,0,0),end/length)));++used;
                }
                if(!used)attach(PxSphereGeometry(radius),PxTransform(PxIdentity));
            }
            PxRigidBodyExt::setMassAndUpdateInertia(*body.actor,MassOf(body));
        }
        return complete;
    }
    enum class Response { Passive, Balance, Brace, Limp };
    void Step(float dt) {
        using namespace physx;
        if (!config.activeRagdoll || !hips) {
            response = Response::Passive;
            DriveMuscles(0.f);
            return;
        }
        const PxVec3 worldUp(0.f, 1.f, 0.f);
        const auto pose = hips->actor->getGlobalPose();
        const PxVec3 up = pose.q.rotate(hips->initial.q.rotateInv(worldUp));
        const PxVec3 velocity = hips->actor->getLinearVelocity();
        const float impact = (velocity - previousVelocity).magnitude();
        previousVelocity = velocity;
        braceRemaining = (std::max)(0.f, braceRemaining - dt);
        stunRemaining = (std::max)(0.f, stunRemaining - dt);
        if (impact > config.impactThreshold) {
            braceRemaining = config.braceTime;
            if (impact > 2.f * config.impactThreshold) stunRemaining = config.braceTime;
        }

        const auto* scene = hips->actor->getScene();
        auto supported = [&](const Body* foot) {
            if (!foot || !scene) return false;
            PxRaycastBuffer hit;
            const PxQueryFilterData filter(PxQueryFlag::eSTATIC);
            const auto origin = foot->actor->getGlobalPose().p + worldUp * .05f;
            return scene->raycast(origin, -worldUp, config.radius + .12f, hit, PxHitFlag::eDEFAULT, filter)
                && hit.block.normal.dot(worldUp) > .5f;
        };
        const bool onFeet = supported(leftFoot) || supported(rightFoot);
        const float upright = up.dot(worldUp);
        if (stunRemaining > 0 || (upright < .35f && braceRemaining <= 0)) response = Response::Limp;
        else if (braceRemaining > 0 || (!onFeet && velocity.y < -1.5f) || (onFeet && upright < .8f)) response = Response::Brace;
        else response = onFeet ? Response::Balance : Response::Limp;

        const float strength = config.muscleStrength;
        DriveMuscles(response == Response::Balance ? strength : response == Response::Brace ? strength * .55f : 0.f);
        if (response == Response::Balance && !hips->actor->isSleeping()) {
            PxVec3 omega = hips->actor->getAngularVelocity();
            omega.y = 0.f;
            PxVec3 torque = up.cross(worldUp) * (28.f * strength) - omega * (6.f * strength);
            hips->actor->addTorque(torque, PxForceMode::eACCELERATION, false);
        }
        if (response == Response::Brace && velocity.magnitudeSquared() > .25f) {
            const PxVec3 direction = velocity.getNormalized();
            const PxVec3 headPosition = head ? head->actor->getGlobalPose().p : pose.p + up * .35f;
            for (auto* hand : {leftHand, rightHand}) {
                if (!hand) continue;
                const auto target = headPosition + direction * .25f;
                auto force = (target - hand->actor->getGlobalPose().p) * 28.f
                    - (hand->actor->getLinearVelocity() - velocity) * 5.f;
                const auto length = force.magnitude();
                if (length > 18.f) force *= 18.f / length;
                force *= strength * hand->actor->getMass();
                hand->actor->addForce(force);
                hips->actor->addForce(-force);
            }
        }
    }
    void DriveMuscles(float strength) {
        if (strength == appliedStrength) return;
        appliedStrength = strength;
        using namespace physx;
        const PxD6JointDrive drive(100.f * strength, 15.f * strength, 85.f * strength);
        for (auto* joint : joints) joint->setDrive(PxD6Drive::eSLERP, drive);
    }
    EnginePhysics::RagdollSettings config;
    Body *hips = nullptr, *head = nullptr, *leftFoot = nullptr, *rightFoot = nullptr,
         *leftHand = nullptr, *rightHand = nullptr;
    Response response = Response::Passive;
    physx::PxVec3 previousVelocity{0.f};
    float braceRemaining = 0.f, stunRemaining = 0.f, appliedStrength = -1.f;
    std::vector<Body> bodies;std::vector<physx::PxD6Joint*> joints;
    physx::PxAggregate* aggregate=nullptr;physx::PxMaterial* material=nullptr;
    std::vector<int> parents;std::vector<Matrix4x4> initialPose;Matrix4x4 modelWorld;
};
}
#endif
