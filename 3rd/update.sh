#!/usr/bin/env bash
#
# 更新 3rd/ 下除 protobuf(子模块) 外的第三方依赖到最新 release 版本
#
# 用法:
#   3rd/update.sh                       # 原封更新全部(不打本地补丁)
#   3rd/update.sh --patch               # 全部更新并重新应用本地定制补丁
#   3rd/update.sh fkYAML toml11         # 只更新指定依赖
#   3rd/update.sh --patch fkYAML        # 更新指定依赖并打补丁
#
# 本地定制补丁(仅 --patch 时应用):
#   fkYAML  - 浮点输出改用 to_chars/max_digits10, 保证可往返(上游默认 6 位有效数字会丢精度)
#   pugixml - pugiconfig.hpp 打开 PUGIXML_HEADER_ONLY(serdes 为纯头文件库, 需随 include 编译)
#
# 可用依赖: fkYAML nlohmann pugixml toml11
# 指定版本(默认取 GitHub latest release):
#   toml11_TAG=v4.4.0 3rd/update.sh toml11
#
# 联网走系统代理: 如 export https_proxy=http://127.0.0.1:49375

set -euo pipefail

PATCH=0

THIRD_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${THIRD_DIR}/.." && pwd)"

log() {
    printf '[update_3rd] %s\n' "$*"
}

die() {
    printf '[update_3rd] ERROR: %s\n' "$*" >&2
    exit 1
}

command -v curl >/dev/null 2>&1 || die "curl is required"

# 查询仓库最新 release 的 tag; 失败返回空
latest_tag() {
    local repo="$1"
    curl -fsSL "https://api.github.com/repos/${repo}/releases/latest" \
        | sed -n 's/.*"tag_name"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p'
}

# 解析目标 tag: 优先环境变量 <dep>_TAG, 否则查 latest release
resolve_tag() {
    local dep="$1" repo="$2"
    local var="${dep}_TAG"
    local tag="${!var:-}"
    if [[ -z "${tag}" ]]; then
        tag="$(latest_tag "${repo}" || true)"
    fi
    [[ -n "${tag}" ]] || die "failed to resolve latest release tag for ${repo}"
    printf '%s' "${tag}"
}

# 下载单个文件到临时目录
fetch() {
    local repo="$1" tag="$2" path="$3" out="$4"
    curl -fsSL "https://raw.githubusercontent.com/${repo}/${tag}/${path}" -o "${out}" \
        || die "download failed: ${repo}@${tag}:${path}"
    [[ -s "${out}" ]] || die "downloaded empty file: ${repo}@${tag}:${path}"
}

# 版本号读取(用于打印更新前后版本)
first_version() {
    awk '{
        if (match($0, /version [0-9][0-9.]*/)) {
            print substr($0, RSTART + 8, RLENGTH - 8)
            exit
        }
    }' "$1"
}
version_fkYAML() {
    first_version "${THIRD_DIR}/fkYAML/node.hpp"
}
version_nlohmann() {
    first_version "${THIRD_DIR}/nlohmann/json.hpp"
}
version_pugixml() {
    first_version "${THIRD_DIR}/pugixml/pugixml.hpp"
}
version_toml11() {
    awk '
        /#define TOML11_VERSION_MAJOR/ { maj = $3 }
        /#define TOML11_VERSION_MINOR/ { min = $3 }
        /#define TOML11_VERSION_PATCH/ { pat = $3 }
        END { if (maj != "") print maj "." min "." pat }
    ' "${THIRD_DIR}/toml11/toml.hpp"
}

update_fkYAML() {
    local repo="fktn-k/fkYAML"
    local tag old
    tag="$(resolve_tag fkYAML "${repo}")"
    old="$(version_fkYAML || true)"

    local tmp
    tmp="$(mktemp -d)"
    fetch "${repo}" "${tag}" "single_include/fkYAML/node.hpp" "${tmp}/node.hpp"

    # 本地定制: 浮点默认 6 位有效数字会丢精度, 改用 to_chars/max_digits10 保证可往返
    if [[ "${PATCH}" == 1 ]]; then
        awk '
        $0 == "    std::ostringstream oss;" { buf = $0; stage = 1; next }
        stage == 1 && $0 == "    oss << v;" { buf = buf ORS $0; stage = 2; next }
        stage == 2 && $0 == "    s = oss.str();" {
            print "#if FK_YAML_HAS_TO_CHARS"
            print "    // std::to_chars: 最短可往返表示(与 JSON 风格一致)"
            print "    char buf[64];"
            print "    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);"
            print "    s.assign(buf, static_cast<std::size_t>(ptr - buf));"
            print "#else"
            print "    std::ostringstream oss;"
            print "    // 默认 6 位有效数字会丢精度(如 25.0000001 -> 25.0); 用 max_digits10 保证可往返"
            print "    oss.precision(std::numeric_limits<FloatType>::max_digits10);"
            print "    oss << v;"
            print "    s = oss.str();"
            print "#endif"
            stage = 0; next
        }
        stage > 0 { print buf; stage = 0 }
        { print }
    ' "${tmp}/node.hpp" > "${tmp}/node.hpp.new"
        grep -q "max_digits10" "${tmp}/node.hpp.new" \
            || die "failed to apply float precision patch to fkYAML node.hpp"
        mv "${tmp}/node.hpp.new" "${tmp}/node.hpp"
    else
        log "fkYAML: --patch not set, upstream float formatting kept (round-trip may lose precision)"
    fi

    mv "${tmp}/node.hpp" "${THIRD_DIR}/fkYAML/node.hpp"
    rm -rf "${tmp}"

    log "fkYAML: ${old:-unknown} -> $(version_fkYAML || echo unknown) (${tag})"
}

update_nlohmann() {
    local repo="nlohmann/json"
    local tag old
    tag="$(resolve_tag nlohmann "${repo}")"
    old="$(version_nlohmann || true)"

    local tmp
    tmp="$(mktemp -d)"
    fetch "${repo}" "${tag}" "single_include/nlohmann/json.hpp" "${tmp}/json.hpp"
    mv "${tmp}/json.hpp" "${THIRD_DIR}/nlohmann/json.hpp"
    rm -rf "${tmp}"

    log "nlohmann: ${old:-unknown} -> $(version_nlohmann || echo unknown) (${tag})"
}

update_pugixml() {
    local repo="zeux/pugixml"
    local tag old
    tag="$(resolve_tag pugixml "${repo}")"
    old="$(version_pugixml || true)"

    local tmp
    tmp="$(mktemp -d)"
    fetch "${repo}" "${tag}" "src/pugixml.hpp" "${tmp}/pugixml.hpp"
    fetch "${repo}" "${tag}" "src/pugixml.cpp" "${tmp}/pugixml.cpp"
    fetch "${repo}" "${tag}" "src/pugiconfig.hpp" "${tmp}/pugiconfig.hpp"

    # 本地定制: serdes 为纯头文件库, 需开启 PUGIXML_HEADER_ONLY
    local cfg="${tmp}/pugiconfig.hpp"
    if [[ "${PATCH}" == 1 ]]; then
        if grep -qE '^[[:space:]]*//[[:space:]]*#define[[:space:]]+PUGIXML_HEADER_ONLY' "${cfg}"; then
            sed -i -E 's|^[[:space:]]*//[[:space:]]*#define[[:space:]]+PUGIXML_HEADER_ONLY.*$|// Switch to header-only version (serdes为纯头文件库, pugixml随include自动编译, 无需单独编译pugixml.cpp)\n#define PUGIXML_HEADER_ONLY|' "${cfg}"
        elif ! grep -qE '^[[:space:]]*#define[[:space:]]+PUGIXML_HEADER_ONLY' "${cfg}"; then
            sed -i 's|^#define HEADER_PUGICONFIG_HPP$|#define HEADER_PUGICONFIG_HPP\n\n// Switch to header-only version (serdes为纯头文件库, pugixml随include自动编译, 无需单独编译pugixml.cpp)\n#define PUGIXML_HEADER_ONLY|' "${cfg}"
        fi
        grep -qE '^[[:space:]]*#define[[:space:]]+PUGIXML_HEADER_ONLY' "${cfg}" \
            || die "failed to enable PUGIXML_HEADER_ONLY in pugiconfig.hpp"
    else
        log "pugixml: --patch not set, upstream pugiconfig.hpp kept (PUGIXML_HEADER_ONLY not enabled)"
    fi

    mv "${tmp}/pugixml.hpp" "${THIRD_DIR}/pugixml/pugixml.hpp"
    mv "${tmp}/pugixml.cpp" "${THIRD_DIR}/pugixml/pugixml.cpp"
    mv "${tmp}/pugiconfig.hpp" "${THIRD_DIR}/pugixml/pugiconfig.hpp"
    rm -rf "${tmp}"

    log "pugixml: ${old:-unknown} -> $(version_pugixml || echo unknown) (${tag})"
}

update_toml11() {
    local repo="ToruNiina/toml11"
    local tag old
    tag="$(resolve_tag toml11 "${repo}")"
    old="$(version_toml11 || true)"

    local tmp
    tmp="$(mktemp -d)"
    fetch "${repo}" "${tag}" "single_include/toml.hpp" "${tmp}/toml.hpp"
    mv "${tmp}/toml.hpp" "${THIRD_DIR}/toml11/toml.hpp"
    rm -rf "${tmp}"

    log "toml11: ${old:-unknown} -> $(version_toml11 || echo unknown) (${tag})"
}

ALL_DEPS=(fkYAML nlohmann pugixml toml11)

main() {
    local targets=()
    for arg in "$@"; do
        case "${arg}" in
        --patch) PATCH=1 ;;
        *) targets+=("${arg}") ;;
        esac
    done

    if [[ "${PATCH}" == 1 ]]; then
        log "local patches enabled"
    fi

    if [[ ${#targets[@]} -eq 0 ]]; then
        targets=("${ALL_DEPS[@]}")
    fi

    for dep in "${targets[@]}"; do
        case "${dep}" in
        fkYAML) update_fkYAML ;;
        nlohmann) update_nlohmann ;;
        pugixml) update_pugixml ;;
        toml11) update_toml11 ;;
        *) die "unknown dependency: ${dep} (supported: ${ALL_DEPS[*]})" ;;
        esac
    done

    log "done. Run build & tests to verify: cmake --build build && ctest --test-dir build"
}

main "$@"
