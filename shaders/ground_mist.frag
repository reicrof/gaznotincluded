#version 450
#extension GL_GOOGLE_include_directive : require
#define FW_VOLUME_DENSITY
#include "fw_volume.glsl"
#include "volume_noise.glsl"

// Neighbouring patches sample the same moving weather in world metres.
// The box only bounds the ray march. Density vanishes before every face.
float fwVolumeDensity(FwVolumePoint p) {
    // Both noise fields are in [0,1]. Bound the layer before each lookup.
    // The porch also has suspended haze above it, so it needs both fields.
    const float floorHeight = .22, bankRise = 1.65, curlRise = .61;
    if (p.params.x == 0. && p.world.y >= floorHeight + bankRise + curlRise) return 0.;
    vec3 wind = vec3(.54, 0., .13) * p.seconds;
    vec3 q = (p.world - wind) * vec3(.116, .29, .145);
    float bank = plumeNoise(q);
    float base = floorHeight + bankRise * bank;
    if (p.params.x == 0. && p.world.y >= base + curlRise) return 0.;
    float curl = plumeNoise(vec3(q.z, q.y, -q.x) * 2.37 + bank * 1.4 + p.seconds * .046);
    float height = base + curlRise * curl;
    vec3 edge = 1. - smoothstep(vec3(.42, .36, .42), vec3(.99), abs(p.local));
    float layer = 1. - smoothstep(.02, height, p.world.y);
    float wisps = smoothstep(.18, .83, .69 * bank + .31 * curl);
    float haze = p.params.x * (.4 + .6 * wisps);
    return edge.x * edge.y * edge.z * (layer * (.12 + 1.55 * wisps) + haze);
}
