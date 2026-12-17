# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
#
# .slr (ShieldLED recording) codec: portable C, no ESP-IDF dependency in the
# source; also compiled on the host by tools/test_slr.py.
idf_component_register(
    SRCS "slr_format.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES shieldnet
)
