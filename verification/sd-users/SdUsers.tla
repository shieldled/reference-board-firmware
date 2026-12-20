---- MODULE SdUsers ----
\* Copyright (c) 2026 BlackShield LDA
\* SPDX-License-Identifier: Apache-2.0
\* The SD unmount hand-over against FatFs users (main/sd_card.c, main/http_api.c, main/slr_play.c).
\* Promise: the VFS is never freed while an sd_card_acquire() that returned true is unreleased.
EXTENDS Naturals, FiniteSets

CONSTANTS Acts,   \* actors: "H" (HTTP task), "B" (button task), "T" (reboot task)
          Users,  \* actors that acquire: H, B
          Unm,    \* actors that unmount: B, T
          Max,    \* rounds per actor
          Mut     \* "none" or one deliberately broken guard: "nocheck", "nowait", "noskip", "swap"

VARIABLES sd,       \* s_state: "M" mounted, "C" closing, "U" unmounted
          users,    \* s_users
          pc,       \* per-actor program counter
          cnt,      \* rounds started per actor
          seen,     \* acquirer's loaded s_state (swap variant only)
          late,     \* ghost: this acquire's increment came after the unmounter's CAS
          nn,       \* unmounter's last load of s_users
          vfs,      \* ghost: "mounted" or "freed" (esp_vfs_fat_sdcard_unmount ran)
          timedOut  \* ghost: the unmounter's wait reached SD_USERS_WAIT_MS with users left

vars == <<sd, users, pc, cnt, seen, late, nn, vfs, timedOut>>

TypeOK == users >= 0   \* the configASSERT in sd_card_release

Init == /\ sd = "M" /\ users = 0 /\ pc = [a \in Acts |-> "idle"] /\ cnt = [a \in Acts |-> 0]
        /\ seen = [a \in Acts |-> "M"] /\ late = [a \in Acts |-> FALSE] /\ nn = [a \in Acts |-> 0]
        /\ vfs = "mounted" /\ timedOut = FALSE

Go(a, p) == pc' = [pc EXCEPT ![a] = p]

\* ---- round start ----
Start(a) \* a user begins sd_card_acquire (or an unmounter begins sd_card_unmount)
    == /\ pc[a] = "idle" /\ cnt[a] < Max
       /\ \E nx \in ((IF a \in Users THEN {IF Mut = "swap" THEN "ld" ELSE "inc"} ELSE {}) \cup (IF a \in Unm THEN {"cas"} ELSE {})) : Go(a, nx)
       /\ cnt' = [cnt EXCEPT ![a] = cnt[a] + 1]
       /\ UNCHANGED <<sd, users, seen, late, nn, vfs, timedOut>>
Finish(a) == /\ pc[a] = "idle" /\ cnt[a] = Max /\ Go(a, "done") /\ UNCHANGED <<sd, users, cnt, seen, late, nn, vfs, timedOut>>

\* ---- sd_card_acquire (main/sd_card.c:acquire) ----
AcqInc(a) \* atomic_fetch_add(&s_users, 1)
    == /\ pc[a] = "inc" \/ (pc[a] = "inc2" /\ Mut = "swap")
       /\ users' = users + 1 /\ late' = [late EXCEPT ![a] = (sd # "M")]
       /\ Go(a, IF Mut = "swap" THEN (IF seen[a] = "M" THEN "fs" ELSE "bo") ELSE "ld")
       /\ UNCHANGED <<sd, cnt, seen, nn, vfs, timedOut>>
AcqLoad(a) \* atomic_load(&s_state) != SD_MOUNTED -> back out
    == /\ pc[a] = "ld"
       /\ IF Mut = "swap" THEN (seen' = [seen EXCEPT ![a] = sd] /\ Go(a, "inc2"))
          ELSE (UNCHANGED seen /\ Go(a, IF (sd = "M" \/ Mut = "nocheck") THEN "fs" ELSE "bo"))
       /\ UNCHANGED <<sd, users, cnt, late, nn, vfs, timedOut>>
AcqBack(a) \* atomic_fetch_sub(&s_users, 1), return false
    == /\ pc[a] = "bo" /\ users' = users - 1 /\ Go(a, "idle") /\ UNCHANGED <<sd, cnt, seen, late, nn, vfs, timedOut>>

\* ---- the user's FatFs calls, then sd_card_release ----
FsEnd(a) \* the last FatFs call returns (the call may last any number of steps)
    == /\ pc[a] = "fs" /\ Go(a, "rel") /\ UNCHANGED <<sd, users, cnt, seen, late, nn, vfs, timedOut>>
Release(a) \* atomic_fetch_sub(&s_users, 1)
    == /\ pc[a] = "rel" /\ users' = users - 1 /\ Go(a, "idle") /\ UNCHANGED <<sd, cnt, seen, late, nn, vfs, timedOut>>

\* ---- sd_card_unmount (main/sd_card.c:unmount) ----
Cas(a) \* atomic_compare_exchange_strong(&s_state, MOUNTED -> CLOSING)
    == /\ pc[a] = "cas"
       /\ (IF sd = "M" THEN (sd' = "C" /\ Go(a, IF Mut = "nowait" THEN "free" ELSE "wl"))
           ELSE (UNCHANGED sd /\ Go(a, "lose")))
       /\ UNCHANGED <<users, cnt, seen, late, nn, vfs, timedOut>>
Lose(a) \* second caller: waits while s_state is closing, then returns
    == /\ pc[a] = "lose" /\ sd # "C" /\ Go(a, "idle") /\ UNCHANGED <<sd, users, cnt, seen, late, nn, vfs, timedOut>>
WaitLoad(a) \* n = atomic_load(&s_users)
    == /\ pc[a] = "wl" /\ nn' = [nn EXCEPT ![a] = users] /\ Go(a, "wd") /\ UNCHANGED <<sd, users, cnt, seen, late, vfs, timedOut>>
WaitDecide(a) \* n == 0: go on; else sleep 10 ms and load again, or the wait ends (SD_USERS_WAIT_MS)
    == /\ pc[a] = "wd"
       /\ \/ (nn[a] = 0 /\ Go(a, "free") /\ UNCHANGED timedOut)
          \/ (nn[a] # 0 /\ Go(a, "wl") /\ UNCHANGED timedOut)
          \/ (nn[a] # 0 /\ timedOut' = TRUE /\ Go(a, IF Mut = "noskip" THEN "free" ELSE "skip"))
       /\ UNCHANGED <<sd, users, cnt, seen, late, nn, vfs>>
Skip(a) \* !u: log, s_state = UNMOUNTED, return; the VFS stays mounted
    == /\ pc[a] = "skip" /\ sd' = "U" /\ Go(a, "idle") /\ UNCHANGED <<users, cnt, seen, late, nn, vfs, timedOut>>
Free(a) \* esp_vfs_fat_sdcard_unmount
    == /\ pc[a] = "free" /\ vfs' = "freed" /\ Go(a, "setU") /\ UNCHANGED <<sd, users, cnt, seen, late, nn, timedOut>>
SetU(a) \* atomic_store(&s_state, SD_UNMOUNTED)
    == /\ pc[a] = "setU" /\ sd' = "U" /\ Go(a, "idle") /\ UNCHANGED <<users, cnt, seen, late, nn, vfs, timedOut>>

Done == /\ \A a \in Acts : pc[a] = "done" /\ UNCHANGED vars

Next == Done \/ \E a \in Acts : \/ Start(a) \/ Finish(a) \/ AcqInc(a) \/ AcqLoad(a) \/ AcqBack(a) \/ FsEnd(a) \/ Release(a)
                               \/ Cas(a) \/ Lose(a) \/ WaitLoad(a) \/ WaitDecide(a) \/ Skip(a) \/ Free(a) \/ SetU(a)
Spec == Init /\ [][Next]_vars

\* ---- properties ----
Inv1 == ~(vfs = "freed" /\ \E a \in Acts : pc[a] \in {"fs", "rel"})  \* (1) never freed under a FatFs call
Inv2 == \A a \in Acts : pc[a] \in {"fs", "rel"} => ~late[a]                   \* (2) an acquire after the CAS never does a FatFs call
Inv3 == timedOut => vfs = "mounted"                                \* (3) the timeout leaves the card mounted

NoTimeout == ~timedOut   \* witness only: the timeout branch is reachable (expected violated)
====
