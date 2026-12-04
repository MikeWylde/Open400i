#!/usr/bin/env bash
# Run the source-portability pilot with locally installed open-source tools.
# No compiler or runtime is downloaded implicitly by this script.
set -uo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${repo_root}/build/languages"
mkdir -p "${build_dir}"

ran=0
failed=0

if command -v cobc >/dev/null 2>&1; then
    cobc_version="$(cobc --version | sed -n '1p')"
    echo "COBOL: ${cobc_version}"
    if cobc -std=cobol85 -x "${repo_root}/examples/languages/cobol/total.cob" \
        -o "${build_dir}/total-cobol"; then
        ran=$((ran + 1))
        actual="${build_dir}/total-cobol.out"
        if "${build_dir}/total-cobol" >"${actual}" && \
            diff -u "${repo_root}/examples/languages/expected/total.txt" "${actual}"; then
            echo "PASS: COBOL output matches expected output."
        else
            echo "FAIL: COBOL program did not produce the expected output." >&2
            failed=$((failed + 1))
        fi
    else
        echo "FAIL: COBOL example did not compile." >&2
        failed=$((failed + 1))
    fi
else
    echo "SKIP: COBOL check requires GnuCOBOL (cobc), tested with -std=cobol85."
fi

if [[ -n "${JARIKO_JAR:-}" && -f "${JARIKO_JAR}" ]]; then
    if ! command -v java >/dev/null 2>&1; then
        echo "FAIL: JARIKO_JAR is set, but Java is not on PATH." >&2
        failed=$((failed + 1))
    else
        echo "RPG: $(java -version 2>&1 | sed -n '1p')"
        echo "RPG: $(basename "${JARIKO_JAR}")"
        rpg_log="${build_dir}/total-rpg.log"
        if java -jar "${JARIKO_JAR}" \
            "${repo_root}/examples/languages/rpg/total.rpgle" >"${rpg_log}" 2>&1; then
            ran=$((ran + 1))
            cat "${rpg_log}"
            echo "NOTE: JaRIKo exited successfully; review its DSPLY text above."
        else
            cat "${rpg_log}" >&2
            echo "FAIL: JaRIKo could not execute the RPG example." >&2
            failed=$((failed + 1))
        fi
    fi
else
    echo "SKIP: RPG check requires a JaRIKo fat JAR; set JARIKO_JAR=/path/to/rpgJavaInterpreter-core-all.jar."
fi

if (( failed > 0 )); then
    exit 1
fi
if (( ran == 0 )); then
    echo "ERROR: no language example ran; install the documented tools and retry." >&2
    exit 2
fi
echo "Language checks completed (${ran} example(s) executed)."
