# Python bindings (experimental)
pybind11_add_module(minicpp pybridge.cpp)
target_link_libraries(minicpp PRIVATE copl)
# copl already resolves its CUDA device code (src/CMakeLists.txt). A second device
# link here, built with pybind11's -flto, leaves fatbinData undefined with gcc.
if(GPU_BACKEND STREQUAL "CUDA")
    set_target_properties(minicpp PROPERTIES CUDA_RESOLVE_DEVICE_SYMBOLS OFF)
endif()

# Type stubs (minicpp.pyi), next to the module, from its signatures and docstrings:
# editors and type checkers find them there.
add_custom_command(TARGET minicpp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=$<TARGET_FILE_DIR:minicpp>
                ${Python_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gendoc.py
                --pyi $<TARGET_FILE_DIR:minicpp>/minicpp.pyi
        COMMENT "Generating minicpp.pyi"
        VERBATIM)

set(PYTHON_DOCS_SOURCE ${PROJECT_SOURCE_DIR}/docs/python)

if(BUILD_TESTING)
    # Documentation coverage: every function, class, method and property of the module
    # has a docstring, and every argument a name (see test_docs.py).
    add_test(NAME testPythonDocs
             COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=$<TARGET_FILE_DIR:minicpp>
                     ${Python_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_docs.py)
    # Failures versus errors raised by Python code during a search (see test_search_errors.py).
    add_test(NAME testPythonSearchErrors
             COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=$<TARGET_FILE_DIR:minicpp>
                     ${Python_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_search_errors.py)
    set_tests_properties(testPythonSearchErrors PROPERTIES TIMEOUT 60)
    # The examples of the Python guide (docs/python/examples): each checks its own result.
    file(GLOB PYTHON_GUIDE_EXAMPLES ${PYTHON_DOCS_SOURCE}/examples/*.py)
    foreach(example ${PYTHON_GUIDE_EXAMPLES})
        get_filename_component(name ${example} NAME_WE)
        add_test(NAME testPythonGuide_${name}
                 COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=$<TARGET_FILE_DIR:minicpp>
                         ${Python_EXECUTABLE} ${example})
    endforeach()
endif()

# The Python documentation site (Sphinx): cmake --build build --target python-docs,
# into build/docs/python/html. The sources are copied to the build tree, where the API
# reference (api/*.rst) is generated from the compiled module.
find_program(SPHINX_BUILD sphinx-build)
if(SPHINX_BUILD)
    set(PYTHON_DOCS_BUILD ${PROJECT_BINARY_DIR}/docs/python)
    add_custom_target(python-docs
            COMMAND ${CMAKE_COMMAND} -E rm -rf ${PYTHON_DOCS_BUILD}/src
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${PYTHON_DOCS_SOURCE} ${PYTHON_DOCS_BUILD}/src
            COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=$<TARGET_FILE_DIR:minicpp>
                    ${Python_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gendoc.py
                    --api-dir ${PYTHON_DOCS_BUILD}/src/api
            COMMAND ${SPHINX_BUILD} -q -W --keep-going -b html ${PYTHON_DOCS_BUILD}/src ${PYTHON_DOCS_BUILD}/html
            DEPENDS minicpp
            COMMENT "Building the Python documentation in ${PYTHON_DOCS_BUILD}/html"
            VERBATIM)
else()
    message(STATUS "sphinx-build not found: no python-docs target")
endif()
