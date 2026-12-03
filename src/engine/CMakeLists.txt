add_library(ac_engine STATIC
    # ── 脚本引擎 ──
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_type.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_type.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_diagnostic.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_diagnostic.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_lexer.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_lexer.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_parser.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_parser.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_parser_expr.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_parser_stmt.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_interpreter.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_interpreter.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_interpreter_expr.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_interpreter_stmt.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_debugger.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_debugger.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_builtin_eval.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_builtin_eval.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_object_manager.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_object_manager.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_executor.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_executor.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_type_checker.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_type_checker.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_engine.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_engine.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ast_visitor.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ast_visitor.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/undeclared_ident_validator.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/undeclared_ident_validator.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_validator.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_validator.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_compiler.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_compiler.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_opcode.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_vm.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_vm.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_module_io.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_module_io.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_bytecode_cache.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_bytecode_cache.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_semantic_service.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_semantic_service.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_builtin_loader.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_builtin_loader.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_symbol_table.h"
    "${PROJECT_SOURCE_DIR}/src/engine/script/ac_symbol_table.cpp"
    # ── 模板引擎 ──
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_engine.h"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_engine.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_validator.h"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_validator.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_ast.h"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_lexer.h"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_lexer.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_parser.h"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_parser.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_renderer.h"
    "${PROJECT_SOURCE_DIR}/src/engine/tpl/tpl_renderer.cpp"
    # ── 校验 / 重命名 / 语义 ──
    "${PROJECT_SOURCE_DIR}/src/engine/schema_validator.h"
    "${PROJECT_SOURCE_DIR}/src/engine/schema_validator.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/validation_result.h"
    "${PROJECT_SOURCE_DIR}/src/engine/json_validator.h"
    "${PROJECT_SOURCE_DIR}/src/engine/json_validator.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/rename/symbol_rename.h"
    "${PROJECT_SOURCE_DIR}/src/engine/rename/symbol_rename.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/semantic/workspace_index.h"
    "${PROJECT_SOURCE_DIR}/src/engine/semantic/workspace_index.cpp"
    # ── 内置函数 ──
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_str.h"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_str.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_file.h"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_file.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_json.h"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_json.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_mgr.h"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_mgr.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_args.h"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_builtin.h"
    "${PROJECT_SOURCE_DIR}/src/engine/function/fun_builtin.cpp"
    "${PROJECT_SOURCE_DIR}/src/engine/ac_language.h"
    # ── 非界面工具（util/common）──
    "${PROJECT_SOURCE_DIR}/src/util/common/util_json.h"
    "${PROJECT_SOURCE_DIR}/src/util/common/util_json.cpp"
    "${PROJECT_SOURCE_DIR}/src/util/common/util_file.h"
    "${PROJECT_SOURCE_DIR}/src/util/common/util_file.cpp"
    "${PROJECT_SOURCE_DIR}/src/util/common/path_resolver.h"
    "${PROJECT_SOURCE_DIR}/src/util/common/path_resolver.cpp"
    "${PROJECT_SOURCE_DIR}/src/util/common/http_client.h"
    "${PROJECT_SOURCE_DIR}/src/util/common/http_client.cpp"
    "${PROJECT_SOURCE_DIR}/src/util/common/ac_log.h"
    "${PROJECT_SOURCE_DIR}/src/util/common/workspace_diag.h"
    "${PROJECT_SOURCE_DIR}/src/util/common/workspace_diag.cpp"
    "${PROJECT_SOURCE_DIR}/src/util/common/workspace_iter.h"
)
target_include_directories(ac_engine PUBLIC
    ${PROJECT_SOURCE_DIR}
)
target_compile_definitions(ac_engine PUBLIC
    PROJECT_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    # 调试模式宏：需要调试 ac 引擎 / 模板引擎日志时取消注释
    # AC_DEBUG
)
target_link_libraries(ac_engine
    PUBLIC
        ac_core
        Qt::Core
        Qt::Network
)

if(AC_BUILD_IDE)
  add_library(ac_engine_db STATIC function/fun_db.h function/fun_db.cpp)
  target_link_libraries(ac_engine_db PUBLIC ac_engine PRIVATE
    "${PROJECT_SOURCE_DIR}/third_party/mysql-connector-c/lib/libmysql.lib")
  target_include_directories(ac_engine_db PRIVATE
    "${PROJECT_SOURCE_DIR}/third_party/mysql-connector-c/include")
endif()
