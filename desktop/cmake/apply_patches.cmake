# 给 CUI 源码打本地补丁（patches/，说明见 DEPENDENCIES.md），可在任何状态的源码目录上重复执行。
# 用法：cmake -DCHATLY_PATCHES="a.patch|b.patch" -P apply_patches.cmake（工作目录为 CUI 源码根目录）
#
# 后面的补丁会改写前面补丁加的行（ime-preedit 改 ime-key-order 的行），逐个“反向 dry-run 成功即视为已打过”
# 在已打全的目录上会误判，所以整串处理：
#   1. 源码目录里的 stamp（补丁文件名 + SHA-256）与本次一致：已是最新，什么也不做。
#   2. 否则把补丁涉及的文件复制到临时目录，反复尝试反向应用（任何顺序、能干净反向的就反向），
#      直到没有补丁能再反向——全新目录、已打全的目录、只打过旧补丁子集的目录都回到原始源码；
#   3. 在临时目录上按顺序正向应用全部补丁，全部成功才把文件拷回源码目录并写 stamp；任何一步失败即终止配置，
#      源码目录保持原样。
# 原件来源（第 2 步，依次尝试）：源码目录的 .chatly-cui-orig/（第一次处理时保存）→ FetchContent 留下的下载包
# （CHATLY_CUI_ARCHIVE，下载时已按 URL_HASH 校验）→ 最后才反向应用退回。前两种不依赖反向，已打过的补丁内容后来
# 改了（反向必然失败），或补丁之间互相改写导致反向顺序不唯一，都能从原件整串重打。
string(REPLACE "|" ";" CHATLY_PATCHES "${CHATLY_PATCHES}")   # 列表经命令行传入时用 | 分隔
get_filename_component(root "." ABSOLUTE)
set(stamp_file "${root}/.chatly-cui-patches")
set(work "${root}/.chatly-patch-work")
set(orig "${root}/.chatly-cui-orig")

set(stamp "")
set(files "")
foreach(p IN LISTS CHATLY_PATCHES)
    get_filename_component(name "${p}" NAME)
    file(SHA256 "${p}" h)
    string(APPEND stamp "${name} ${h}\n")
    file(STRINGS "${p}" heads REGEX "^\\+\\+\\+ b/")
    foreach(line IN LISTS heads)
        string(REGEX REPLACE "^\\+\\+\\+ b/([^\t]+).*$" "\\1" f "${line}")
        list(APPEND files "${f}")
    endforeach()
endforeach()
list(REMOVE_DUPLICATES files)

if(EXISTS "${stamp_file}")
    file(READ "${stamp_file}" old)
    if(old STREQUAL stamp)
        message(STATUS "CUI 补丁已是最新（${stamp_file}）")
        return()
    endif()
endif()

# 没有原件目录时从下载包解出一份原件（只解到临时目录，取补丁涉及的文件）
set(pristine "")
set(unpack "${root}/.chatly-cui-unpack")
file(REMOVE_RECURSE "${unpack}")
if(NOT EXISTS "${orig}" AND CHATLY_CUI_ARCHIVE AND EXISTS "${CHATLY_CUI_ARCHIVE}")
    file(MAKE_DIRECTORY "${unpack}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E tar xf "${CHATLY_CUI_ARCHIVE}" WORKING_DIRECTORY "${unpack}"
                    RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    file(GLOB tops LIST_DIRECTORIES true "${unpack}/*")
    list(LENGTH tops ntops)
    if(rc EQUAL 0 AND ntops EQUAL 1)
        set(pristine "${tops}")
        message(STATUS "CUI 原件取自下载包：${CHATLY_CUI_ARCHIVE}")
    endif()
endif()

file(REMOVE_RECURSE "${work}")
set(need_reverse FALSE)   # 有文件只能从源码目录取（可能已打过补丁）时才需要反向退回
foreach(f IN LISTS files)
    if(NOT EXISTS "${root}/${f}")
        message(FATAL_ERROR "CUI 补丁涉及的文件不存在：${f}（升级 CUI 后先看 DEPENDENCIES.md）")
    endif()
    get_filename_component(d "${work}/${f}" DIRECTORY)
    file(MAKE_DIRECTORY "${d}")
    if(EXISTS "${orig}/${f}")
        file(COPY_FILE "${orig}/${f}" "${work}/${f}")   # 有原件：直接用
    elseif(pristine AND EXISTS "${pristine}/${f}")
        file(COPY_FILE "${pristine}/${f}" "${work}/${f}")
    else()
        set(need_reverse TRUE)
        file(COPY_FILE "${root}/${f}" "${work}/${f}")   # 没有原件（旧目录或新补丁新涉及的文件）：下面反向退回
    endif()
endforeach()

# 2. 退回原始源码：倒序反复尝试，能干净反向（先 dry-run）的就反向
set(applied "")
set(left ${CHATLY_PATCHES})
list(REVERSE left)
set(progress ${need_reverse})
while(progress)
    set(progress FALSE)
    foreach(p IN LISTS left)
        execute_process(COMMAND patch -p1 -R --dry-run -s -f -i "${p}" WORKING_DIRECTORY "${work}"
                        RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
        if(rc EQUAL 0)
            execute_process(COMMAND patch -p1 -R -s -f -i "${p}" WORKING_DIRECTORY "${work}"
                            RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
            if(NOT rc EQUAL 0)
                file(REMOVE_RECURSE "${work}" "${unpack}")
                message(FATAL_ERROR "CUI 补丁反向失败：${p}")
            endif()
            get_filename_component(name "${p}" NAME)
            list(APPEND applied "${name}")
            list(REMOVE_ITEM left "${p}")
            set(progress TRUE)
            break()
        endif()
    endforeach()
endwhile()
if(applied)
    message(STATUS "CUI 源码里已有的补丁（先退回原始源码再整串重打）：${applied}")
endif()

file(REMOVE_RECURSE "${unpack}")

# 原件暂存（只补缺的）；正向全部成功后才改名为原件目录，失败或中断不会留下错误的原件
set(orig_tmp "${root}/.chatly-cui-orig.tmp")
file(REMOVE_RECURSE "${orig_tmp}")
foreach(f IN LISTS files)
    if(NOT EXISTS "${orig}/${f}")
        get_filename_component(d "${orig_tmp}/${f}" DIRECTORY)
        file(MAKE_DIRECTORY "${d}")
        file(COPY_FILE "${work}/${f}" "${orig_tmp}/${f}")
    endif()
endforeach()
# 3. 按顺序正向应用全部补丁
foreach(p IN LISTS CHATLY_PATCHES)
    get_filename_component(name "${p}" NAME)
    execute_process(COMMAND patch -p1 -N -s -f -i "${p}" WORKING_DIRECTORY "${work}" RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        file(REMOVE_RECURSE "${work}" "${orig_tmp}")
        message(FATAL_ERROR "CUI 补丁打不上：${name}（源码不是原始 CUI 加本仓库补丁的某种组合；"
                            "删掉构建目录下的 _deps/cui-src 与 _deps/cui-subbuild 重新配置；升级 CUI 后先看 DEPENDENCIES.md）")
    endif()
    message(STATUS "CUI 补丁：${name}")
endforeach()

if(EXISTS "${orig_tmp}")
    file(GLOB_RECURSE fresh RELATIVE "${orig_tmp}" "${orig_tmp}/*")
    foreach(f IN LISTS fresh)
        get_filename_component(d "${orig}/${f}" DIRECTORY)
        file(MAKE_DIRECTORY "${d}")
        file(RENAME "${orig_tmp}/${f}" "${orig}/${f}")
    endforeach()
    file(REMOVE_RECURSE "${orig_tmp}")
endif()

foreach(f IN LISTS files)
    file(COPY_FILE "${work}/${f}" "${root}/${f}" ONLY_IF_DIFFERENT)   # 内容没变不碰时间戳，免得重编 CUI
endforeach()
file(REMOVE_RECURSE "${work}")
file(WRITE "${stamp_file}" "${stamp}")
