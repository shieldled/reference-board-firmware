---- MODULE SlrPlay ----
\* Copyright (c) 2026 BlackShield LDA
\* SPDX-License-Identifier: Apache-2.0
\* Model of LED source arbitration, the player command handshake and the SD file guard
\* (main/leds.c, main/slr_play.c, main/config.c, main/sd_card.c, main/http_api.c, main/slr_rec.c).
\* Every action is one atomic step in the code (one critical section, one queue operation, one
\* syscall); the comment above it names the code it mirrors.
EXTENDS Naturals, FiniteSets

CONSTANTS MaxSeq, MaxD, DemoOps, Timeouts, FileOps, Unm
Files == {1, 2}

VARIABLES lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem,
          ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu,
          pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk

vars == <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem,
          ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu,
          pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

Done == UNCHANGED vars

\* Messages (commands and replies): e = empty slot.
Empty == [e |-> TRUE, k |-> "", s |-> 0, r |-> "", dg |-> 0, f |-> 0, ok |-> TRUE, cl |-> TRUE]

Upd == {"H", "B"}                                        \* callers of config_update_apply for demo
CA == {"H", "B"} \cup (IF Unm THEN {"T"} ELSE {})        \* callers of the player API
\* H: HTTP task. B: button task. T: the restart owner (reboot or button task, http_restart_now) running sd_card_unmount. P: the player task.
\* The target a demo updater stores: toggle_demo flips the saved value under the lock; h_demo_put sets its own.
DemoTgt(a) == IF a = "B" THEN ~sDemo ELSE tgt[a]

\* lDemo, lPb: s_demo, s_playback (main/leds.c, guarded by s_fb_lock). sDemo: NVS demo (s_settings).
\* cfg: holder of the config lock. fdOpen: the playback fd the player holds (marked busy by plB);
\* nfdOpen: the player's candidate fd, open but not yet marked busy. recB/recFd: the recorder's busy slot and fd.
\* ex: files that exist. dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem: ghosts, never read by a guard
\* (except as the invariants state).
Init ==
    /\ lDemo = FALSE /\ lPb = FALSE /\ sDemo = FALSE /\ cfg = "none"
    /\ dgen = 0 /\ showD = 0 /\ badEnd = FALSE /\ badPub = FALSE /\ nvsFail = FALSE
    /\ delNfd = FALSE /\ badRem = FALSE
    /\ ex = {1} /\ recB = 0 /\ recFd = 0 /\ plB = 0 /\ fdOpen = 0 /\ nfdOpen = 0
    /\ sd = "M" /\ cq = Empty /\ rq = Empty /\ seq = 0 /\ mu = "none"
    /\ pc = [a \in {"H", "B", "T"} |-> "idle"] /\ cmd = [a \in {"H", "B", "T"} |-> Empty]
    /\ mySeq = [a \in {"H", "B", "T"} |-> 0] /\ got = [a \in {"H", "B", "T"} |-> Empty]
    /\ tgt = [a \in {"H", "B", "T"} |-> FALSE] /\ pf = [a \in {"H", "B", "T"} |-> 0]
    /\ pp = "idle" /\ cur = Empty /\ endRet = "none" /\ pErr = FALSE /\ tOk = FALSE


\* h_demo_put main/http_api.c: config_update_apply(apply_demo, apply_demo_live)
HBegDemo ==
    /\ DemoOps /\ pc["H"] = "idle" /\ \E v \in BOOLEAN : tgt' = [tgt EXCEPT !["H"] = v] /\ pc' = [pc EXCEPT !["H"] = "u1"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, pf, pp, cur, endRet, pErr, tOk>>

\* toggle_demo main/button.c: config_update_apply(flip_demo, flip_demo_live)
BBegToggle ==
    /\ DemoOps /\ pc["B"] = "idle" /\ pc' = [pc EXCEPT !["B"] = "u1"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* xSemaphoreTake(config lock s_lock) at config_update_apply, main/config.c
U1(a) ==
    /\ pc[a] = "u1" /\ cfg = "none" /\ cfg' = a /\ pc' = [pc EXCEPT ![a] = "u2"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* fn(&s) then store() (NVS write), main/config.c; a store failure skips apply (err returned, 500 / log)
U2(a) ==
    /\ pc[a] = "u2" /\ ((sDemo' = DemoTgt(a) /\ UNCHANGED nvsFail /\ pc' = [pc EXCEPT ![a] = "u3"]) \/ (nvsFail' = TRUE /\ UNCHANGED sDemo /\ pc' = [pc EXCEPT ![a] = "u4f"]))
    /\ UNCHANGED <<lDemo, lPb, cfg, dgen, showD, badEnd, badPub, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* apply(&s_settings): leds_set_demo(s->demo), under the config lock and s_fb_lock (main/leds.c leds_set_demo, playback_off_locked)
U3(a) ==
    /\ pc[a] = "u3" /\ lDemo' = sDemo /\ lPb' = (IF sDemo THEN FALSE ELSE lPb) /\ dgen' = (IF sDemo THEN dgen + 1 ELSE dgen) /\ pc' = [pc EXCEPT ![a] = "u4"]
    /\ UNCHANGED <<sDemo, cfg, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* *out = s_settings, xSemaphoreGive(config lock); then slr_play_stop_reason("demo") when the result has demo on
U4(a) ==
    /\ pc[a] = "u4" /\ cfg' = "none" /\ (IF sDemo THEN (cmd' = [cmd EXCEPT ![a] = [e |-> FALSE, k |-> "STOP", s |-> 0, r |-> "demo", dg |-> dgen, f |-> 0, ok |-> TRUE, cl |-> TRUE]] /\ pc' = [pc EXCEPT ![a] = "tk"]) ELSE (UNCHANGED cmd /\ pc' = [pc EXCEPT ![a] = "idle"]))
    /\ UNCHANGED <<lDemo, lPb, sDemo, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* config_update_apply returned an error: lock released, no apply, no stop
U4f(a) ==
    /\ pc[a] = "u4f" /\ cfg' = "none" /\ pc' = [pc EXCEPT ![a] = "idle"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* slr_play_start: h_playback_put (H) / slr_play_toggle_default (B)
HBegStart(f) ==
    /\ pc["H"] = "idle" /\ cmd' = [cmd EXCEPT !["H"] = [e |-> FALSE, k |-> "START", s |-> 0, r |-> "", dg |-> 0, f |-> f, ok |-> TRUE, cl |-> TRUE]] /\ pc' = [pc EXCEPT !["H"] = "tk"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* slr_play_start: h_playback_put (H) / slr_play_toggle_default (B)
BBegStart(f) ==
    /\ pc["B"] = "idle" /\ cmd' = [cmd EXCEPT !["B"] = [e |-> FALSE, k |-> "START", s |-> 0, r |-> "", dg |-> 0, f |-> f, ok |-> TRUE, cl |-> TRUE]] /\ pc' = [pc EXCEPT !["B"] = "tk"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* slr_play_stop_reason: h_playback_put "stopped", h_config_put "layout changed"
HBegStop(r) ==
    /\ pc["H"] = "idle" /\ cmd' = [cmd EXCEPT !["H"] = [e |-> FALSE, k |-> "STOP", s |-> 0, r |-> r, dg |-> 0, f |-> 0, ok |-> TRUE, cl |-> TRUE]] /\ pc' = [pc EXCEPT !["H"] = "tk"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* slr_play_toggle_default -> slr_play_stop (button)
BBegStop ==
    /\ pc["B"] = "idle" /\ cmd' = [cmd EXCEPT !["B"] = [e |-> FALSE, k |-> "STOP", s |-> 0, r |-> "stopped", dg |-> 0, f |-> 0, ok |-> TRUE, cl |-> TRUE]] /\ pc' = [pc EXCEPT !["B"] = "tk"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* sd_card_unmount: CAS s_state MOUNTED -> CLOSING, then slr_play_stop (main/sd_card.c)
TBeg ==
    /\ Unm /\ pc["T"] = "idle" /\ sd = "M" /\ sd' = "C" /\ cmd' = [cmd EXCEPT !["T"] = [e |-> FALSE, k |-> "STOP", s |-> 0, r |-> "stopped", dg |-> 0, f |-> 0, ok |-> TRUE, cl |-> TRUE]] /\ pc' = [pc EXCEPT !["T"] = "tk"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, cq, rq, seq, mu, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call(): xSemaphoreTake(s_api), seq = ++s_seq (main/slr_play.c)
Take(a) ==
    /\ pc[a] = "tk" /\ mu = "none" /\ seq < MaxSeq /\ mu' = a /\ seq' = seq + 1 /\ mySeq' = [mySeq EXCEPT ![a] = seq + 1] /\ cmd' = [cmd EXCEPT ![a] = [cmd[a] EXCEPT !.s = seq + 1]] /\ pc' = [pc EXCEPT ![a] = "snd"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call(): xQueueSend(s_cmd, ...) (length 1)
Send(a) ==
    /\ pc[a] = "snd" /\ cq.e /\ cq' = cmd[a] /\ pc' = [pc EXCEPT ![a] = "rcv"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call(): the 5 s deadline passes before the send: xSemaphoreGive(s_api), ESP_ERR_TIMEOUT
SendTO(a) ==
    /\ Timeouts /\ pc[a] = "snd" /\ mu' = "none" /\ pc' = [pc EXCEPT ![a] = "rf"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call(): xQueueReceive(s_reply) with r.seq == seq
RecvOk(a) ==
    /\ pc[a] = "rcv" /\ ~rq.e /\ rq.s = mySeq[a] /\ rq' = Empty /\ got' = [got EXCEPT ![a] = rq] /\ mu' = "none" /\ pc' = [pc EXCEPT ![a] = IF rq.ok THEN "rt" ELSE "re"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, seq, cmd, mySeq, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call(): a reply with another seq is dropped, the wait goes on
RecvSkip(a) ==
    /\ pc[a] = "rcv" /\ ~rq.e /\ rq.s # mySeq[a] /\ rq' = Empty
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, seq, mu, pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call(): the 5 s deadline passes while waiting for the reply: ESP_ERR_TIMEOUT
RecvTO(a) ==
    /\ Timeouts /\ pc[a] = "rcv" /\ mu' = "none" /\ pc' = [pc EXCEPT ![a] = "rf"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* call() returned (true / error / timeout); sd_card_unmount stores SD_UNMOUNTED either way
Ret(a) ==
    /\ pc[a] \in {"rt", "re", "rf"} /\ (IF a = "T" THEN (pc' = [pc EXCEPT ![a] = "done"] /\ tOk' = (pc[a] = "rt") /\ sd' = "U") ELSE (UNCHANGED <<tOk, sd>> /\ pc' = [pc EXCEPT ![a] = "idle"]))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr>>

\* player_task: xQueueReceive(s_cmd) (idle block, or the poll at a record / the wait)
PRecv ==
    /\ pp \in {"idle", "play"} /\ ~cq.e /\ cur' = cq /\ cq' = Empty /\ pp' = "h"
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, endRet, pErr, tOk>>

\* handle_cmd: STOP ends the show unless reason demo and leds_get_demo() is false; START goes to start_file
PHandle ==
    /\ pp = "h" /\ (IF cur.k = "STOP" THEN (IF (fdOpen # 0 /\ ~(cur.r = "demo" /\ ~lDemo)) THEN (pp' = "e1" /\ endRet' = "reply" /\ badEnd' = (badEnd \/ (cur.r = "demo" /\ showD >= cur.dg /\ lPb)) /\ UNCHANGED pErr) ELSE (pp' = "rp" /\ pErr' = FALSE /\ UNCHANGED <<endRet, badEnd>>)) ELSE (pp' = "s0" /\ UNCHANGED <<endRet, badEnd, pErr>>))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, tOk>>

\* xQueueOverwrite(s_reply, &r)
PReply ==
    /\ pp = "rp" /\ rq' = [e |-> FALSE, k |-> "", s |-> cur.s, r |-> "", dg |-> 0, f |-> 0, ok |-> ~pErr, cl |-> (fdOpen = 0 /\ ~lPb)] /\ pp' = (IF fdOpen # 0 THEN "play" ELSE "idle")
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* end_show: close(fd)
E1 ==
    /\ pp = "e1" /\ fdOpen' = 0 /\ pp' = "e2"
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* end_show: under slr_files_lock, slr_files_set_busy(SLR_USER_PLAY, NULL)
E2 ==
    /\ pp = "e2" /\ plB' = 0 /\ pp' = "e3"
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* end_show: leds_set_playback(false) under s_fb_lock (playback_off_locked)
E3 ==
    /\ pp = "e3" /\ lPb' = FALSE /\ pp' = "e4"
    /\ UNCHANGED <<lDemo, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* end_show returns: reply (STOP) or back to the loop
E4 ==
    /\ pp = "e4" /\ pErr' = FALSE /\ endRet' = "none" /\ pp' = (IF endRet = "reply" THEN "rp" ELSE "idle")
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, tOk>>

\* play_step: leds_publish_playback under s_fb_lock: OK only while s_playback, else LEDS_PB_OFF -> end_show("demo")
PPub ==
    /\ pp = "play" /\ ((lPb /\ badPub' = (badPub \/ lDemo) /\ UNCHANGED <<pp, endRet>>) \/ (~lPb /\ pp' = "e1" /\ endRet' = "none" /\ UNCHANGED badPub))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, pErr, tOk>>

\* play_step: natural end, a layout change or a read error -> end_show
PNat ==
    /\ pp = "play" /\ pp' = "e1" /\ endRet' = "none"
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, pErr, tOk>>

\* start_file: slr_name_valid, sd_card_is_mounted()
S0 ==
    /\ pp = "s0" /\ ((sd = "M" /\ pp' = "s1" /\ UNCHANGED pErr) \/ (sd # "M" /\ pErr' = TRUE /\ pp' = "rp"))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, tOk>>

\* start_file: under slr_files_lock: user_busy(REC) refuses, open(path) (nfd open, not busy)
S1 ==
    /\ pp = "s1" /\ (((recB # 0 \/ cur.f \notin ex) /\ pErr' = TRUE /\ pp' = "rp" /\ UNCHANGED nfdOpen) \/ (recB = 0 /\ cur.f \in ex /\ nfdOpen' = cur.f /\ pp' = "s2" /\ UNCHANGED pErr))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, tOk>>

\* start_file: header, layout check and the scan for the first FRAME (no shared state); may refuse
S2 ==
    /\ pp = "s2" /\ ((pp' = "s3" /\ UNCHANGED <<nfdOpen, pErr>>) \/ (nfdOpen' = 0 /\ pErr' = TRUE /\ pp' = "rp"))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, tOk>>

\* start_file swap: under slr_files_lock: user_busy(REC) again, close the old fd, slr_files_set_busy(SLR_USER_PLAY, path)
S3 ==
    /\ pp = "s3" /\ ((recB # 0 /\ nfdOpen' = 0 /\ pErr' = TRUE /\ pp' = "rp" /\ UNCHANGED <<fdOpen, plB>>) \/ (recB = 0 /\ fdOpen' = cur.f /\ plB' = cur.f /\ nfdOpen' = 0 /\ pp' = "s4a" /\ UNCHANGED pErr))
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, tOk>>

\* do_start: config_update_apply takes the config lock
S4a ==
    /\ pp = "s4a" /\ cfg = "none" /\ cfg' = "P" /\ pp' = "s4b"
    /\ UNCHANGED <<lDemo, lPb, sDemo, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* start_fn sets demo false; store() (NVS); a failure releases the lock and plays anyway
S4b ==
    /\ pp = "s4b" /\ ((sDemo' = FALSE /\ pp' = "s4c" /\ UNCHANGED <<nvsFail, cfg>>) \/ (nvsFail' = TRUE /\ cfg' = "none" /\ pp' = "s4d" /\ UNCHANGED sDemo))
    /\ UNCHANGED <<lDemo, lPb, dgen, showD, badEnd, badPub, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* start_apply: leds_set_playback(true) under the config lock and s_fb_lock (clears s_demo, saves and clears s_fb)
S4c ==
    /\ pp = "s4c" /\ lPb' = TRUE /\ lDemo' = FALSE /\ showD' = dgen /\ pp' = "s4rel"
    /\ UNCHANGED <<sDemo, cfg, dgen, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* config_update_apply: xSemaphoreGive(config lock)
S4rel ==
    /\ pp = "s4rel" /\ cfg' = "none" /\ pp' = "s5"
    /\ UNCHANGED <<lDemo, lPb, sDemo, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* after a failed store: leds_set_playback(true) outside the config lock
S4d ==
    /\ pp = "s4d" /\ lPb' = TRUE /\ lDemo' = FALSE /\ showD' = dgen /\ pp' = "s5"
    /\ UNCHANGED <<sDemo, cfg, dgen, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, pErr, tOk>>

\* reply OK
S5 ==
    /\ pp = "s5" /\ pErr' = FALSE /\ pp' = "rp"
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, cur, endRet, tOk>>

\* sd_delete main/http_api.c:839-850: under slr_files_lock, busy check, sd_replace_recover (refuses while STUCK; renames only ~upload.old onto an absent name, deletes only ~ names), then remove()
HDel(f) ==
    /\ FileOps /\ pc["H"] = "idle" /\ f \in ex /\ ~(recB = f \/ plB = f) /\ ex' = ex \ {f} /\ badRem' = (badRem \/ fdOpen = f \/ recFd = f) /\ delNfd' = (delNfd \/ nfdOpen = f)
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* sd_put main/http_api.c:757-761: under slr_files_lock, busy check, and sd_replace_recover (renames only ~upload.old onto an absent name, deletes only ~ names) before the upload
HPut1(f) ==
    /\ FileOps /\ pc["H"] = "idle" /\ ~(recB = f \/ plB = f) /\ pf' = [pf EXCEPT !["H"] = f] /\ pc' = [pc EXCEPT !["H"] = "p2"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pp, cur, endRet, pErr, tOk>>

\* sd_put main/http_api.c:803-810: under slr_files_lock, busy re-check, then sd_replace_commit (main/sd_replace.c) replaces the file
HPut2 ==
    /\ FileOps /\ pc["H"] = "p2" /\ ((~(recB = pf["H"] \/ plB = pf["H"]) /\ ex' = ex \cup {pf["H"]} /\ badRem' = (badRem \/ (pf["H"] \in ex /\ (fdOpen = pf["H"] \/ recFd = pf["H"]))) /\ delNfd' = (delNfd \/ (pf["H"] \in ex /\ nfdOpen = pf["H"]))) \/ ((recB = pf["H"] \/ plB = pf["H"]) /\ UNCHANGED <<ex, badRem, delNfd>>)) /\ pc' = [pc EXCEPT !["H"] = "idle"]
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, recB, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* start_locked main/slr_rec.c:518-530: under slr_files_lock, user_busy(REC) || user_busy(PLAY), no upload journal, exists, open(O_EXCL), set_busy
HRec(f) ==
    /\ FileOps /\ pc["H"] = "idle" /\ recB = 0 /\ plB = 0 /\ f \notin ex /\ ex' = ex \cup {f} /\ recB' = f /\ recFd' = f
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* finish (main/slr_rec.c): close(fd)
RecClose ==
    /\ FileOps /\ recFd # 0 /\ recFd' = 0
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recB, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

\* finish (main/slr_rec.c): under slr_files_lock, slr_files_set_busy(SLR_USER_REC, NULL)
RecClear ==
    /\ FileOps /\ recFd = 0 /\ recB # 0 /\ recB' = 0
    /\ UNCHANGED <<lDemo, lPb, sDemo, cfg, dgen, showD, badEnd, badPub, nvsFail, delNfd, badRem, ex, recFd, plB, fdOpen, nfdOpen, sd, cq, rq, seq, mu, pc, cmd, mySeq, got, tgt, pf, pp, cur, endRet, pErr, tOk>>

Next ==
    \/ HBegDemo
    \/ BBegToggle
    \/ \E a \in Upd : U1(a)
    \/ \E a \in Upd : U2(a)
    \/ \E a \in Upd : U3(a)
    \/ \E a \in Upd : U4(a)
    \/ \E a \in Upd : U4f(a)
    \/ \E f \in Files : HBegStart(f)
    \/ \E f \in Files : BBegStart(f)
    \/ \E r \in {"stopped", "layout"} : HBegStop(r)
    \/ BBegStop
    \/ TBeg
    \/ \E a \in CA : Take(a)
    \/ \E a \in CA : Send(a)
    \/ \E a \in CA : SendTO(a)
    \/ \E a \in CA : RecvOk(a)
    \/ \E a \in CA : RecvSkip(a)
    \/ \E a \in CA : RecvTO(a)
    \/ \E a \in CA : Ret(a)
    \/ PRecv
    \/ PHandle
    \/ PReply
    \/ E1
    \/ E2
    \/ E3
    \/ E4
    \/ PPub
    \/ PNat
    \/ S0
    \/ S1
    \/ S2
    \/ S3
    \/ S4a
    \/ S4b
    \/ S4c
    \/ S4rel
    \/ S4d
    \/ S5
    \/ \E f \in Files : HDel(f)
    \/ \E f \in Files : HPut1(f)
    \/ HPut2
    \/ \E f \in Files : HRec(f)
    \/ RecClose
    \/ RecClear
    \/ Done

Spec == Init /\ [][Next]_vars

\* No updater is between taking the config lock and finishing its apply, and the player is not in its apply.
Quiet == /\ \A a \in Upd : pc[a] \notin {"u1", "u2", "u3", "u4", "u4f", "u5"}
         /\ pp \notin {"s4a", "s4b", "s4c", "s4rel", "s4d"}

\* (1) never s_demo and s_playback
Inv1 == ~(lDemo /\ lPb)
\* (2) no leds_publish_playback returned OK while s_demo was set
Inv2 == ~badPub
\* (3) a true return of slr_play_stop (reason other than "demo") consumed the reply to its own command,
\* and the player had closed the file and cleared playback when it sent that reply
Inv3 == \A a \in CA : (pc[a] = "rt" /\ cmd[a].k = "STOP" /\ cmd[a].r # "demo") => (got[a].s = mySeq[a] /\ got[a].cl)
\* (3t) the timeout branch: a false return promises nothing; the file may still be open (expected violated)
Inv3t == \A a \in CA : (pc[a] = "rf" /\ cmd[a].k = "STOP" /\ cmd[a].r # "demo") => fdOpen = 0
\* (4) no remove or rename over a file the recorder or the player holds open and has marked busy
Inv4 == ~badRem
\* (4w) the player's candidate fd (open, not yet busy) is never removed under it (accepted window; expected violated)
Inv4w == ~delNfd
\* (5) recording and playback never both have a file marked busy
Inv5 == ~(recB # 0 /\ plB # 0)
\* (6) with no demo update in flight and no NVS failure so far, saved demo = live demo
Inv6 == (Quiet /\ ~nvsFail) => (sDemo = lDemo)
\* (7) a show started after a demo-on request is not ended by that request's "demo" STOP
Inv7 == ~badEnd
\* (8) after sd_card_unmount's slr_play_stop returned true, the player holds no file, now or later
Inv8 == (pc["T"] = "done" /\ tOk) => (fdOpen = 0 /\ nfdOpen = 0)

Constr == seq <= MaxSeq /\ dgen <= MaxD
====
