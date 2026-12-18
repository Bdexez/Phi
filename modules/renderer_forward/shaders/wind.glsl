// Both the colour and cutout shadow passes deform the same world vertex.
vec4 phiWindPosition(ObjectData object, vec3 position) {
    vec4 worldPosition = object.model * vec4(position, 1.0);
    // GPU foliage wind sway (static meshes: alphaParams.z == 0, alphaParams.y == windStrength).
    float wind = object.alphaParams.y;
    if (object.alphaParams.z < 0.5 && wind > 0.001) {
        float t = frame.timeAndExtent.x;
        float flex = clamp(max(position.y, 0.0), 0.0, 2.2) * 0.55;
        flex *= flex;
        vec3 basePos = object.model[3].xyz;
        float phase = basePos.x * 0.37 + basePos.z * 0.29;
        float gust = 0.65 + 0.35 * sin(t * 0.55 + basePos.x * 0.08 + basePos.z * 0.06);
        float swayX = sin(t * 1.45 + phase) * 0.72 + sin(t * 2.85 + phase * 1.7 + position.y * 0.9) * 0.28;
        float swayZ = cos(t * 1.18 + phase * 1.3) * 0.68 + sin(t * 2.35 + phase * 0.8 + position.x * 1.4) * 0.32;
        float flutter = sin(t * 4.6 + worldPosition.x * 2.7 + worldPosition.z * 2.3 + worldPosition.y * 1.9) * 0.14;
        worldPosition.x += (swayX + flutter) * wind * flex * gust;
        worldPosition.z += (swayZ - flutter * 0.7) * wind * flex * gust;
        worldPosition.y -= abs(swayX) * wind * flex * 0.06;
    }
    return worldPosition;
}
