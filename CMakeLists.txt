# 指定CMake最低版本要求（兼容大多数Linux系统）
cmake_minimum_required(VERSION 3.10)

# 项目名称（支持C/C++混合编译）
project(kv_store_server C CXX)

# ===================== 基础编译配置 =====================
# 设置C/C++标准（强制使用，不降级）
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 编译选项：调试信息 + 显示关键警告 + 关闭无用警告
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -Wall -Wno-unused-variable -Wno-unused-function")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -Wall -Wno-unused-variable -Wno-unused-function")

# ===================== 输出目录配置（核心需求） =====================
# 1. 可执行文件输出到 项目根目录/bin
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/bin)
# 2. 静态库/动态库输出到 项目根目录/lib
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/lib)
# 3. 中间文件（.o/编译临时文件）输出到 项目根目录/lib/obj
set(OBJ_OUTPUT_DIR ${PROJECT_SOURCE_DIR}/lib/obj)
file(MAKE_DIRECTORY ${OBJ_OUTPUT_DIR}) # 确保目录存在

# ===================== 源文件收集（修正路径：移除kv_store/前缀） =====================
# 核心业务源文件（排除测试文件）
set(CORE_SOURCES
    # C文件（直接引用根目录文件，无前缀）
    io_uring.c
    kvs_alloc.c
    kvs_array.c
    kvs_container_adapter.c
    kvs_hash.c
    kvs_rbtree.c
    kvs_skiplist.c
    kv_strore.c          # 注意：文件名拼写错误（strore→store），建议后续修正
    ntyco.c
    nty_coroutine.c
    reactor.c
    # C++文件（.cc后缀，根目录直接引用）
    kvs_persistence.cc
    kvs_persistence_c.cc
)

# 测试源文件（单独分离）
set(TEST_SOURCES
    testpersistaence.c    # 注意：文件名拼写错误（persistaence→persistence）
    testrcase.c
)

# ===================== 头文件目录 =====================
# 让编译器找到根目录下的所有头文件
include_directories(${PROJECT_SOURCE_DIR})

# ===================== 生成可执行文件（修正源文件逻辑） =====================
# 1. 主程序：bin/server（核心业务，仅用CORE_SOURCES）
add_executable(server ${CORE_SOURCES})
# 设置server的中间文件输出到lib/obj
set_target_properties(server PROPERTIES
    OBJECT_OUTPUT_DIRECTORY ${OBJ_OUTPUT_DIR}
    OBJECT_OUTPUT_DIRECTORY_DEBUG ${OBJ_OUTPUT_DIR}
    OBJECT_OUTPUT_DIRECTORY_RELEASE ${OBJ_OUTPUT_DIR}
)

# 2. 测试程序：bin/testpersistaence（核心+测试，移除主函数文件）
# 先复制核心源文件列表，再移除主函数文件（修正原错误写法）
set(TEST_CORE_SOURCES ${CORE_SOURCES})
list(REMOVE_ITEM TEST_CORE_SOURCES kv_strore.c)
# 合并测试源文件
add_executable(testpersistaence 
    ${TEST_CORE_SOURCES} 
    ${TEST_SOURCES}
)
# 设置测试程序的中间文件输出到lib/obj
set_target_properties(testpersistaence PROPERTIES
    OBJECT_OUTPUT_DIRECTORY ${OBJ_OUTPUT_DIR}
    OBJECT_OUTPUT_DIRECTORY_DEBUG ${OBJ_OUTPUT_DIR}
    OBJECT_OUTPUT_DIRECTORY_RELEASE ${OBJ_OUTPUT_DIR}
)

# ===================== 链接依赖库 =====================
target_link_libraries(server
    pthread
    crypto
    uring
    rt
)
target_link_libraries(testpersistaence
    pthread
    crypto
    uring
)

# ===================== 清理配置 =====================
set_directory_properties(PROPERTIES 
    ADDITIONAL_MAKE_CLEAN_FILES 
    "${PROJECT_SOURCE_DIR}/bin;${PROJECT_SOURCE_DIR}/lib"
)