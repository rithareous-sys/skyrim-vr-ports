cd .; D=/tmp/dxc/bin/dxc; export LD_LIBRARY_PATH=/tmp/dxc/lib; S=soaked/shaders
c(){ n=$1; shift; rm -f /tmp/spv/$n.spv; $D -spirv -T cs_6_0 -O3 -I $S -HV 2018 -Wno-everything -fvk-b-shift 100 0 -fvk-t-shift 0 0 -fvk-s-shift 200 0 -fvk-u-shift 300 0 "$@" $S/WetAndSweat/WetBake.hlsl -Fo /tmp/spv/$n.spv 2>&1 | grep -E 'rror:' | head -8; }
c cloth -E CSWet -D BAKE_WET=1 -D SKINNED=1; c skin -E CSWet -D BAKE_WET=1 -D SKINNED=1 -D FACEGEN=1 -D FACEGEN_RGB_TINT=1; c face -E CSWet -D BAKE_WET=1 -D SKINNED=1 -D FACEGEN=1; c hair -E CSWet -D BAKE_WET=1 -D SKINNED=1 -D HAIR=1; c compose -E CSCompose; c mip -E CSMip
unset LD_LIBRARY_PATH; cd /tmp/wt; python3 run.py 2>&1 | tail -30
