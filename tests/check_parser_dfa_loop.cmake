# Hash the loop only, including case bodies, with normalized line endings.
file(READ "${CSV_PARSER_CORE}" parser_core)
string(REPLACE "\r\n" "\n" parser_core "${parser_core}")
set(begin_marker "// BEGIN PROTECTED DFA LOOP (checked by csv_parser_dfa_loop)\n")
set(end_marker "                // END PROTECTED DFA LOOP\n")
string(FIND "${parser_core}" "${begin_marker}" begin_pos)
string(FIND "${parser_core}" "${end_marker}" end_pos)
string(LENGTH "${begin_marker}" marker_length)
math(EXPR loop_begin "${begin_pos} + ${marker_length}")
if(begin_pos LESS 0 OR end_pos LESS_EQUAL loop_begin)
    message(FATAL_ERROR "Missing or misplaced protected DFA loop markers in ${CSV_PARSER_CORE}")
endif()

math(EXPR loop_length "${end_pos} - ${loop_begin}")
string(SUBSTRING "${parser_core}" ${loop_begin} ${loop_length} dfa_loop)
string(SHA256 loop_hash "${dfa_loop}")
if(NOT loop_hash STREQUAL "b6fc2e4ecffce13d4182ab674fa164e2223fda5b2d5665a3894ac4ad95958cc6")
    message(FATAL_ERROR
        "Protected parser DFA loop changed (${loop_hash}). "
        "Restore incidental edits. For an explicitly requested DFA change, "
        "follow the validation guidance in AGENTS.md and update the fingerprint "
        "alongside the tested change.")
endif()
