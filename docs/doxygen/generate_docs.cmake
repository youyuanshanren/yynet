# generate_docs.cmake — Doxygen documentation generation for yynet
#
# Called from root CMakeLists.txt when YYNET_BUILD_DOC=ON.
# If Doxygen is not found, this script silently returns (no error).
# Set YYNET_BUILD_DOC_PDF=ON to also generate PDF (requires LaTeX).

# ---------------------------------------------------------------------------
# Find Doxygen
# ---------------------------------------------------------------------------
find_package(Doxygen QUIET)

if(NOT DOXYGEN_FOUND)
    message(STATUS "Doxygen not found — documentation will not be built. "
                   "Install Doxygen (https://www.doxygen.nl/) and re-configure "
                   "with -DYYNET_BUILD_DOC=ON to enable.")
    return()
endif()

message(STATUS "Doxygen found: ${DOXYGEN_EXECUTABLE}")

# ---------------------------------------------------------------------------
# Locate Doxyfile
# ---------------------------------------------------------------------------
set(YYNET_DOXYFILE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/docs/doxygen")
set(YYNET_DOXYFILE "${YYNET_DOXYFILE_DIR}/Doxyfile")

if(NOT EXISTS "${YYNET_DOXYFILE}")
    message(WARNING "Doxyfile not found at ${YYNET_DOXYFILE} — skipping documentation.")
    return()
endif()

# ---------------------------------------------------------------------------
# PDF option
# ---------------------------------------------------------------------------
option(YYNET_BUILD_DOC_PDF "Also generate PDF documentation (requires LaTeX)" OFF)

if(YYNET_BUILD_DOC_PDF)
    set(YYNET_GENERATE_LATEX "YES")
    find_program(YYNET_PDFLATEX pdflatex)
    if(YYNET_PDFLATEX)
        set(YYNET_LATEX_CMD "${YYNET_PDFLATEX}")
        set(YYNET_LATEX_ARGS "-interaction=nonstopmode -halt-on-error")
    else()
        find_program(YYNET_TECTONIC tectonic)
        if(YYNET_TECTONIC)
            set(YYNET_LATEX_CMD "${YYNET_TECTONIC}")
            set(YYNET_LATEX_ARGS "")
        else()
            message(WARNING "Neither pdflatex nor tectonic found — PDF generation disabled. "
                           "Install texlive or tectonic to enable PDF output.")
            set(YYNET_GENERATE_LATEX "NO")
        endif()
    endif()
else()
    set(YYNET_GENERATE_LATEX "NO")
endif()

# ---------------------------------------------------------------------------
# Configure Doxyfile (substitute @VAR@ placeholders)
# ---------------------------------------------------------------------------
set(YYNET_DOXYFILE_OUT "${CMAKE_CURRENT_BINARY_DIR}/Doxyfile.configured")

file(READ "${YYNET_DOXYFILE}" YYNET_DOXYFILE_CONTENT)

string(REPLACE "@PROJECT_VERSION@" "${PROJECT_VERSION}"
       YYNET_DOXYFILE_CONTENT "${YYNET_DOXYFILE_CONTENT}")
string(REPLACE "@yynet_SOURCE_DIR@" "${yynet_SOURCE_DIR}"
       YYNET_DOXYFILE_CONTENT "${YYNET_DOXYFILE_CONTENT}")
string(REPLACE "@CMAKE_CURRENT_BINARY_DIR@" "${CMAKE_CURRENT_BINARY_DIR}"
       YYNET_DOXYFILE_CONTENT "${YYNET_DOXYFILE_CONTENT}")
string(REPLACE "@GENERATE_LATEX@" "${YYNET_GENERATE_LATEX}"
       YYNET_DOXYFILE_CONTENT "${YYNET_DOXYFILE_CONTENT}")

file(WRITE "${YYNET_DOXYFILE_OUT}" "${YYNET_DOXYFILE_CONTENT}")

# ---------------------------------------------------------------------------
# Custom target: docs
# ---------------------------------------------------------------------------
set(YYNET_DOC_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/doxygen/html")

add_custom_target(
    docs
    COMMAND ${DOXYGEN_EXECUTABLE} "${YYNET_DOXYFILE_OUT}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    COMMENT "Generating Doxygen documentation (output: ${YYNET_DOC_OUT_DIR})"
    VERBATIM
)

# ---------------------------------------------------------------------------
# PDF compilation (POST_BUILD)
# ---------------------------------------------------------------------------
if(YYNET_GENERATE_LATEX STREQUAL "YES")
    set(YYNET_LATEX_DIR "${CMAKE_CURRENT_BINARY_DIR}/doxygen/latex")
    set(YYNET_PDF_OUT "${YYNET_LATEX_DIR}/refman.pdf")

    add_custom_command(
        TARGET docs POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E echo "Compiling PDF documentation..."
        COMMAND ${YYNET_LATEX_CMD} ${YYNET_LATEX_ARGS} refman.tex
        WORKING_DIRECTORY "${YYNET_LATEX_DIR}"
        COMMENT "Compiling PDF (output: ${YYNET_PDF_OUT})"
        VERBATIM
    )
endif()

# Install docs (optional — only if DESTDIR or CMAKE_INSTALL_PREFIX is set)
install(
    DIRECTORY "${YYNET_DOC_OUT_DIR}/"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/doxygen/html"
    OPTIONAL
    COMPONENT documentation
)
