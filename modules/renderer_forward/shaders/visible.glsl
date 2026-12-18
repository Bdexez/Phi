// Static draws tag firstInstance. For ordinary meshes binding 1 is unused.
layout(std430, set = 2, binding = 1) readonly buffer Visibility { uint visibleIds[]; };
uint objectIndex() {
    const uint tag = 1u << 30;
    uint id = uint(gl_InstanceIndex);
    if ((id & tag) != 0u) return visibleIds[id ^ tag];
    return id;
}
