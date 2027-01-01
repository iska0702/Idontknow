#pragma once
#include <algorithm>
#include <cmath>
#include <istream>
#include <ostream>
#include <sstream>
#include <string>
namespace EnginePhysics {
struct RagdollSettings {
    bool useProjectDefaults=true,gravity=true,ccd=true;
    float mass=70,radius=.08f,angularDamping=.5f,linearDamping=.1f,jointLimit=45;
    bool activeRagdoll = false;
    float muscleStrength = 1.f, braceTime = .45f, impactThreshold = 3.f;
    float friction = .5f, restitution = .3f;
    bool boneCapsules = false; // Colliders run along the bones instead of a sphere at each joint
    bool massByPart = false;   // Shares below instead of equal masses
    // Percent of the total mass; both arms and both legs together.
    float headShare = 8.f, torsoShare = 46.f, armsShare = 10.f, legsShare = 36.f;
    static RagdollSettings TestSkeleton() {
        RagdollSettings settings;
        settings.useProjectDefaults = false;
        settings.radius = .06f;
        settings.boneCapsules = settings.massByPart = true;
        return settings;
    }
    void Sanitize(){
        auto clamp=[](float& value,float lo,float hi,float fallback){value=std::isfinite(value)?(std::clamp)(value,lo,hi):fallback;};
        clamp(mass,1,1000,70);clamp(radius,.01f,.5f,.08f);clamp(angularDamping,0,20,.5f);clamp(linearDamping,0,20,.1f);clamp(jointLimit,5,120,45);
        clamp(muscleStrength,.1f,2.f,1.f);clamp(braceTime,.1f,1.5f,.45f);clamp(impactThreshold,1.f,12.f,3.f);
        clamp(friction,0.f,2.f,.5f);clamp(restitution,0.f,1.f,.3f);
        clamp(headShare,1.f,100.f,8.f);clamp(torsoShare,1.f,100.f,46.f);clamp(armsShare,1.f,100.f,10.f);clamp(legsShare,1.f,100.f,36.f);
    }
};
inline void WriteRagdoll(std::ostream& out,const RagdollSettings& s){out<<"RAGDOLL_SETTINGS "<<s.useProjectDefaults<<' '<<s.mass<<' '<<s.radius<<' '<<s.angularDamping<<' '<<s.linearDamping<<' '<<s.jointLimit<<' '<<s.gravity<<' '<<s.ccd<<' '<<s.activeRagdoll<<' '<<s.muscleStrength<<' '<<s.braceTime<<' '<<s.impactThreshold
    <<' '<<s.friction<<' '<<s.restitution<<' '<<s.boneCapsules<<' '<<s.massByPart<<' '<<s.headShare<<' '<<s.torsoShare<<' '<<s.armsShare<<' '<<s.legsShare<<'\n';}
inline bool ReadRagdoll(const std::string& tag,std::istream& in,RagdollSettings& s){
    if(tag!="RAGDOLL_SETTINGS")return false;
    RagdollSettings candidate;
    if (in >> candidate.useProjectDefaults >> candidate.mass >> candidate.radius >> candidate.angularDamping
        >> candidate.linearDamping >> candidate.jointLimit >> candidate.gravity >> candidate.ccd) {
        std::string tail;
        std::getline(in, tail);
        std::istringstream extra(tail);
        bool active; float strength, duration, threshold;
        if (extra >> active >> strength >> duration >> threshold) {
            candidate.activeRagdoll = active;
            candidate.muscleStrength = strength;
            candidate.braceTime = duration;
            candidate.impactThreshold = threshold;
            auto body = candidate;
            if (extra >> body.friction >> body.restitution >> body.boneCapsules >> body.massByPart
                >> body.headShare >> body.torsoShare >> body.armsShare >> body.legsShare) candidate = body;
        }
        candidate.Sanitize();
        s = candidate;
    }
    return true;
}
}
