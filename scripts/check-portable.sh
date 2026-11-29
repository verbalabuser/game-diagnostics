#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
for configuration in Debug Release; do
    build_dir="${project_root}/build/portable/${configuration}"
    mkdir -p "${build_dir}"
    if [[ "${configuration}" == Debug ]]; then
        flags=(-O0 -g)
    else
        flags=(-O2 -DNDEBUG)
    fi

    gcc -std=c11 -Wall -Wextra -Werror -pedantic "${flags[@]}" \
        -I"${project_root}/include" -I"${project_root}/driver" \
        -c "${project_root}/driver/gd_validate.c" -o "${build_dir}/gd_validate.o"
    g++ -std=c++20 -Wall -Wextra -Werror -pedantic "${flags[@]}" \
        -I"${project_root}/include" -I"${project_root}/src/common" \
        -I"${project_root}/driver" \
        "${project_root}/src/common/protocol.cpp" \
        "${project_root}/src/common/device_status.cpp" \
        "${project_root}/src/common/telemetry_codec.cpp" \
        "${project_root}/src/common/goldsrc_demo.cpp" \
        "${project_root}/src/common/simulation.cpp" \
        "${project_root}/src/common/scene_view.cpp" \
        "${project_root}/src/common/targeting.cpp" \
        "${project_root}/tests/common_tests/main.cpp" \
        "${build_dir}/gd_validate.o" \
        -o "${build_dir}/common_tests"
    g++ -std=c++20 -Wall -Wextra -Werror -pedantic "${flags[@]}" \
        -I"${project_root}/src/common" \
        "${project_root}/src/common/goldsrc_demo.cpp" \
        "${project_root}/src/demo_inspect/main.cpp" \
        -o "${build_dir}/Cs16DemoInspect"
    gcc -std=c11 -Wall -Wextra -Werror -pedantic "${flags[@]}" \
        -I"${project_root}/include" \
        "${project_root}/tests/common_tests/protocol_c_smoke.c" \
        -o "${build_dir}/protocol_c_smoke"
    # SimHost (named pipes, Phase 5) and Viewer (Direct2D, Phase 4) are
    # Windows-only; their portable logic is covered by common_tests above.

    "${build_dir}/common_tests"
    "${build_dir}/protocol_c_smoke"
    printf 'Portable %s checks passed.\n' "${configuration}"
done
