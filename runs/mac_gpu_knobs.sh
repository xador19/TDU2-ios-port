#!/bin/bash
# runs/mac_gpu_knobs.sh: the Mac's GPU-limited frame rate (120 cap, the phone's 60 fps settings)
# with one setting changed per run. Prints runs/mac_cpu.sh's line for each.
cd "$(dirname "$0")/.."
C=(--pinyon_shift_fh1_render_fps_limit=120 --fh1_resolve_skip_memory=2 --tdu2_quality_distance=0.8
   --tdu2_quality_object_distance=0.8)
run() { name="$1"; shift; SECS=100 runs/mac_cpu.sh "k_$name" "${C[@]}" "$@" 2>&1 | tail -1; }
if [ $# -gt 0 ]; then name="$1"; shift; run "$name" "$@"; exit; fi
run base
run aniso1 --anisotropic_override=1
run refl0 --native_v2_reflection_faces=0
run shadowdist --tdu2_quality_shadow_distance=0.5
run slices --tdu2_quality_shadow_slices=0.5
run ground --tdu2_quality_ground_count=0.5
run mass --tdu2_quality_mass_instances=0.5
run lod --tdu2_quality_lod_factor=0.7
run dist06 --tdu2_quality_distance=0.6 --tdu2_quality_object_distance=0.6
run noresolve --fh1_debug_skip_resolve_dispatches=true
run base2
