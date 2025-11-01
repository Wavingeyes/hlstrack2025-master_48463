############################################################
## This file is generated automatically by Vivado HLS.
## Please DO NOT edit it.
## Copyright (C) 1986-2019 Xilinx, Inc. All Rights Reserved.
############################################################
open_project hmac_sha256_test
set_top test_hmac_sha256
add_files ../tests/hmac/sha256/Makefile
add_files ../tests/hmac/sha256/SUBMISSION_GUIDE_Linux.md
add_files ../tests/hmac/sha256/SUBMISSION_GUIDE_Windows.md
add_files -blackbox ../tests/hmac/sha256/description.json
add_files ../tests/hmac/sha256/gld.dat
add_files ../tests/hmac/sha256/hls_config.tmpl
add_files ../tests/hmac/sha256/run_hls.tcl
add_files ../tests/hmac/sha256/test.cpp
add_files -tb ../tests/hmac/sha256/Makefile
add_files -tb ../tests/hmac/sha256/SUBMISSION_GUIDE_Linux.md
add_files -tb ../tests/hmac/sha256/SUBMISSION_GUIDE_Windows.md
add_files -tb ../tests/hmac/sha256/description.json
add_files -tb ../tests/hmac/sha256/gld.dat
add_files -tb ../tests/hmac/sha256/hls_config.tmpl
add_files -tb ../tests/hmac/sha256/run_hls.tcl
add_files -tb ../tests/hmac/sha256/test.cpp
open_solution "solution1"
set_part {xc7z020clg484-1}
create_clock -period 10 -name default
set_clock_uncertainty 0.5
#source "./hmac_sha256_test/solution1/directives.tcl"
csim_design -clean -O -setup
csynth_design
cosim_design
export_design -format ip_catalog
