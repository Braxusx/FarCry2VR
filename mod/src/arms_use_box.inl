// candidate box in front of the body: {vtbl, flag, half extents[3], centre[3], rotation quaternion[4]} - turned to the head
typedef void (__fastcall *ShapeQuery_t)(void* world, void* edx, float* shape, void* filter, void* results, int z);
static void __fastcall Use_BoxQuery(void* world, void* edx, float* shape, void* filter, void* results, int z) {
    bool changed=false;float originalDepth=0,originalPose[7]{};
    float head[3],direction[3];
    if (shape && UseAimRay(head, direction)) {
        // the game put the box (half depth hy) hy + 0.2 m ahead of the body along the body's heading (the box's own +Y)
        float* c = shape + 5; float* q = shape + 8; const float L = shape[3] + 0.2f;
        typedef float* (__fastcall *Rot_t)(const float* q, void* edx, float* out, const float* v);
        alignas(16) float qq[4], v[4] = { 0, 1, 0, 0 }, fb[4] = {}; memcpy(qq, q, 16);
        ((Rot_t)A(0x10032EE0))(qq, nullptr, fb, v);
        float f[3] = { direction[0], direction[1], 0 }; float fl = sqrtf(f[0] * f[0] + f[1] * f[1]);
        if (fl > 0.2f && L > 0.05f && L < 3.0f && fabsf(fb[0] * fb[0] + fb[1] * fb[1] - 1.0f) < 0.1f) {
            originalDepth=shape[3];memcpy(originalPose,shape+5,sizeof originalPose);changed=true;
            f[0] /= fl; f[1] /= fl;
            // The native box omits the first 20 cm. In room scale an object
            // can lie there while still being reachable and directly visible.
            // Extend only its near end to 15 cm behind the eyes, retaining the
            // original far end. Candidate checks still own reach/LOS/eligibility.
            const float centre=L-.175f;
            shape[3]+=.175f;
            c[0] = head[0] + f[0] * centre; c[1] = head[1] + f[1] * centre;
            alignas(16) float nq[4]; AimQuatFromDir(f, nq, "interaction box"); memcpy(q, nq, 16);
            static int nl = 0; if (nl++ < 2) LOG("interaction-116: candidate box follows the head (near -0.15 m, centre %.2f m; head %.2f %.2f)", centre, f[0], f[1]);
        }
    }
    ((ShapeQuery_t)A(0x1048DCE0))(world, edx, shape, filter, results, z);
    if (g_useThread == GetCurrentThreadId() && results && shape) { g_useBoxHits = ((uint32_t*)results)[1]; memcpy(g_useBox, shape + 2, 24); }
    // The native shape may be reused; never accumulate the near-end extension.
    if(changed) { shape[3]=originalDepth;memcpy(shape+5,originalPose,sizeof originalPose); }
}
