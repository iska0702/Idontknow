// Loads the real test skeleton, recognises its bones and lets it fall.
#include "Physics/Ragdoll.h"
#include "PhysicsTestWorld.h"
#include "Animation/Ozz/OzzImporter.h"
#include "Renderer/Renderer.h"
#include "ThirdParty/Libraries/ufbx.h"
#include <iostream>
#include <memory>
std::vector<uint8_t> Renderer::LoadFromPak(const std::wstring&) { return {}; }

int main(int argc, char** argv) {
    using namespace EngineAnim;
    using namespace DirectX;
    if (argc != 2) return 1;
    OzzSkeleton skeleton;
    if (!OzzImporter::ExtractSkeletonFromFBX(argv[1], skeleton)) return 2;
    const auto mapping = BoneClassifierAI::Get().ClassifySkeleton(skeleton);
    const std::pair<HumanoidBone, const char*> expected[]{
        {HumanoidBone::Hips, "Hips"}, {HumanoidBone::Neck, "Neck"}, {HumanoidBone::Head, "Head"},
        {HumanoidBone::LeftShoulder, "LeftShoulder"}, {HumanoidBone::LeftUpperArm, "LeftArm"},
        {HumanoidBone::LeftLowerArm, "LeftForeArm"}, {HumanoidBone::LeftHand, "LeftHand"},
        {HumanoidBone::RightShoulder, "RightShoulder"}, {HumanoidBone::RightUpperArm, "RightArm"},
        {HumanoidBone::RightLowerArm, "RightForeArm"}, {HumanoidBone::RightHand, "RightHand"},
        {HumanoidBone::LeftUpperLeg, "LeftUpLeg"}, {HumanoidBone::LeftLowerLeg, "LeftLeg"},
        {HumanoidBone::LeftFoot, "LeftFoot"}, {HumanoidBone::LeftToes, "LeftToeBase"},
        {HumanoidBone::RightUpperLeg, "RightUpLeg"}, {HumanoidBone::RightLowerLeg, "RightLeg"},
        {HumanoidBone::RightFoot, "RightFoot"}, {HumanoidBone::RightToes, "RightToeBase"}};
    bool recognised = true;
    for (const auto& [bone, name] : expected) {
        const int joint = mapping.GetJoint(bone);
        if (joint >= 0 && skeleton.GetJoint(joint).name == name) continue;
        std::cerr << GetHumanoidBoneInfo(bone).idName << " is " << (joint < 0 ? "missing" : skeleton.GetJoint(joint).name) << '\n';
        recognised = false;
    }
    if (!recognised) return 3;

    auto& physics = EnginePhysics::PhysicsSystem::Get();
    if (!physics.Initialize(nullptr)) return 4;
    // As thin as the floor of a level: a fast body must not pass through it.
    auto* floor = PxCreateStatic(*physics.GetPhysics(), PxTransform(PxVec3(0, -.05f, 0)),
        PxBoxGeometry(50, .05f, 50), *physics.GetDefaultMaterial());
    physics.GetScene()->addActor(*floor);
    const auto& standing = skeleton.GetBindPoseModelMatrices();
    // Visible bones: every vertex follows one joint.
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> file(ufbx_load_file(argv[1], nullptr, nullptr), ufbx_free_scene);
    if (!file || file->meshes.count != 1 || file->skin_deformers.count != 1) return 9;
    struct Part { int joint; std::vector<XMFLOAT3> points; };
    std::vector<Part> parts;
    size_t skinned = 0;
    for (const auto* cluster : file->skin_deformers.data[0]->clusters) {
        Part part{skeleton.FindJointIndex(cluster->bone_node->name.data), {}};
        for (const uint32_t vertex : cluster->vertices) {
            const auto p = file->meshes.data[0]->vertices.data[vertex];
            part.points.emplace_back(float(p.x), float(p.y), float(p.z));
        }
        skinned += part.points.size();
        parts.push_back(std::move(part));
    }
    if (skinned != file->meshes.data[0]->num_vertices) return 10;
    const auto& unbind = skeleton.GetInverseBindPoseMatrices();
    Ragdoll doll;
    struct Case { float drop, pitch, roll; };
    for (const auto [drop, pitch, roll] : {Case{0, 0, 0}, Case{1, 0, 0}, Case{1, XM_PIDIV2, 0}, Case{1, -XM_PIDIV2, 0},
            Case{1, 0, XM_PIDIV2}, Case{1, 0, -XM_PIDIV2}, Case{20, 0, 0}}) {
        const auto world = XMMatrixRotationRollPitchYaw(pitch, 0, roll) * XMMatrixTranslation(0, drop, 0);
        if (!doll.Start(skeleton, mapping, standing, world, EnginePhysics::RagdollSettings::TestSkeleton())) return 5;
        if (doll.BodyCount() != 22 || std::abs(doll.TotalMass() - 70.f) > .05f) {
            for (const auto& [bone, joint] : mapping.boneToJoint)
                std::cerr << skeleton.GetJoint(joint).name << " = " << GetHumanoidBoneInfo(bone).idName << '\n';
            std::cerr << doll.BodyCount() << " bodies, " << doll.TotalMass() << " kg\n";
            return 6;
        }
        float fastest = 0;
        for (int i = 0; i < 600; ++i) {
            physics.GetScene()->simulate(1.f / 60);
            physics.GetScene()->fetchResults(true);
            fastest = (std::max)(fastest, doll.Speed());
        }
        float low = 10, high = -10, stretch = 0;
        const auto pose = doll.Pose();
        auto at = [](const Matrix4x4& m) { return XMVectorSet(m.m[3][0], m.m[3][1], m.m[3][2], 0); };
        for (size_t i = 0; i < pose.size(); ++i) {
            const float height = XMVectorGetY(XMVector3TransformCoord(at(pose[i]), world));
            low = (std::min)(low, height);
            high = (std::max)(high, height);
            if (const int parent = skeleton.GetParentIndex(int(i)); parent >= 0) {
                const float now = XMVectorGetX(XMVector3Length(at(pose[i]) - at(pose[parent])));
                const float before = XMVectorGetX(XMVector3Length(at(standing[i]) - at(standing[parent])));
                stretch = (std::max)(stretch, std::abs(now - before));
            }
        }
        float sunk = 0;
        std::string deepest;
        for (const auto& part : parts) {
            const auto placed = unbind[part.joint].ToXM() * pose[part.joint].ToXM() * world;
            float lowest = 10;
            for (const auto& point : part.points) lowest = (std::min)(lowest, XMVectorGetY(XMVector3TransformCoord(XMLoadFloat3(&point), placed)));
            if (lowest < -.02f) deepest += " " + skeleton.GetJoint(part.joint).name + " " + std::to_string(int(lowest * -1000)) + " mm";
            sunk = (std::min)(sunk, lowest);
        }
        std::cout << "Drop " << drop << " m: joints at " << low << ".." << high << " m, rest speed " << doll.Speed()
            << " m/s, fastest " << fastest << " m/s, bone stretch " << stretch << " m, below floor:" << (deepest.empty() ? " nothing" : deepest) << std::endl;
        if (!std::isfinite(low + high + stretch) || low < -.01f || high > .8f || doll.Speed() > .1f) return 7;
        
        if (sunk < -.045f) return 11;
        if (fastest > 25 || stretch > .02f) return 8;
        doll.Reset();
    }
    floor->release();
    std::cout << "Ragdoll skeleton: bones recognised, 70 kg body falls and comes to rest\n";
}
