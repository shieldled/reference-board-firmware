---- MODULE SlrRec ----
\* Copyright (c) 2026 BlackShield LDA
\* SPDX-License-Identifier: Apache-2.0
\* Model of the recorder ring in main/slr_rec.c and the unmount hand-over in main/sd_card.c.
\* The player (main/slr_play.c) is abstracted to its busy slot (pbusy) and its stop in sd_card_unmount.
\* Every action is one atomic step in the code; the comment names the code it mirrors.
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS Slots, Cap, MaxGen, MaxTicket, Unm, Pl  \* Unm: the button task and/or the reboot task ("B1", "B2"): sd_card_unmount

Stoppers == {"Ht"} \cup Unm  \* callers of slr_rec_stop
Actors == {"Ag", "Ht", "Wr"} \cup Unm

VARIABLES sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket,
          doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, pc, myT, wItemT, wRet, fgen, pbusy, pp

vars == <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket,
          doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, pc, myT, wItemT, wRet, fgen, pbusy, pp>>

Item(k, s, t) == [k |-> k, s |-> s, t |-> t]

Init ==
    /\ sFree = Slots /\ q = <<>> /\ pushHeld = 0 /\ wHold = 0
    /\ slotGen = [s \in Slots |-> 0] /\ pushGen = 0
    /\ on = FALSE /\ gen = 0 /\ stopQ = FALSE /\ qTicket = 0 /\ ticket = 0
    /\ doneT = 0 /\ sem = 0 /\ busy = FALSE /\ fdOpen = FALSE /\ wOpen = FALSE
    /\ curGen = 0 /\ written = {} /\ sd = "M" /\ ctl = "none"
    /\ pc = [a \in Actors |-> "idle"] /\ myT = [a \in Actors |-> 0] /\ wItemT = 0 /\ wRet = "idle" /\ fgen = 0
    /\ pbusy = FALSE /\ pp = [a \in Actors |-> "none"]

\* ---- agent task: slr_rec_push (main/slr_rec.c:406) ----
AgOn \* if (!atomic_load(&s_on)) return;
    == /\ pc["Ag"] = "idle" /\ on /\ pc' = [pc EXCEPT !["Ag"] = "g"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
AgGen \* gen = atomic_load(&s_gen)
    == /\ pc["Ag"] = "g" /\ pushGen' = gen /\ pc' = [pc EXCEPT !["Ag"] = "t"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
AgDrop \* xQueueReceive(s_free) fails: s_dropped++, return
    == /\ pc["Ag"] = "t" /\ sFree = {} /\ pc' = [pc EXCEPT !["Ag"] = "idle"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
AgTake \* xQueueReceive(s_free, &i, 0) + fill the slot (gen)
    == /\ pc["Ag"] = "t" /\ \E s \in sFree :
          /\ sFree' = sFree \ {s} /\ pushHeld' = s /\ slotGen' = [slotGen EXCEPT ![s] = pushGen]
       /\ pc' = [pc EXCEPT !["Ag"] = "send"]
       /\ UNCHANGED <<q, wHold, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
AgSend \* xQueueSend(s_work, &item, 0) succeeds
    == /\ pc["Ag"] = "send" /\ q' = Append(q, Item("F", pushHeld, 0)) /\ pushHeld' = 0
       /\ pc' = [pc EXCEPT !["Ag"] = "idle"] /\ UNCHANGED <<sFree, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
AgSendFail \* xQueueSend fails: the slot goes back into s_free, s_dropped++
    == /\ pc["Ag"] = "send" /\ sFree' = sFree \cup {pushHeld} /\ pushHeld' = 0
       /\ pc' = [pc EXCEPT !["Ag"] = "idle"] /\ UNCHANGED <<q, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>

\* ---- writer task (main/slr_rec.c writer_task, on_start, on_frame, finish) ----
WrRecv \* xQueueReceive(s_work)
    == /\ pc["Wr"] = "idle" /\ q # <<>>
       /\ q' = Tail(q)
       /\ LET it == Head(q) IN
          \/ /\ it.k = "START" /\ pc' = [pc EXCEPT !["Wr"] = "start"] /\ UNCHANGED <<wHold, wItemT, fgen, pbusy, pp>>
          \/ /\ it.k = "F" /\ pc' = [pc EXCEPT !["Wr"] = "frame"] /\ wHold' = it.s /\ UNCHANGED wItemT
          \/ /\ it.k = "STOP" /\ pc' = [pc EXCEPT !["Wr"] = "stop1"] /\ wItemT' = it.t /\ UNCHANGED wHold
       /\ UNCHANGED <<sFree, pushHeld, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wRet, fgen, pbusy, pp>>
WrStart \* on_start: take over fd, cur_gen = s_gen
    == /\ pc["Wr"] = "start" /\ wOpen' = TRUE /\ curGen' = gen /\ pc' = [pc EXCEPT !["Wr"] = "idle"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrFrame \* on_frame: the slot.gen != cur_gen discard, else append; the slot goes back to s_free
    == /\ pc["Wr"] = "frame"
       /\ written' = (IF wOpen /\ slotGen[wHold] = curGen THEN written \cup {<<fgen, slotGen[wHold]>>} ELSE written)
       /\ sFree' = sFree \cup {wHold} /\ wHold' = 0 /\ pc' = [pc EXCEPT !["Wr"] = "idle"]
       /\ UNCHANGED <<q, pushHeld, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrErr \* a write error, size limit or layout change: finish(reason) from the idle loop
    == /\ pc["Wr"] = "idle" /\ wOpen /\ pc' = [pc EXCEPT !["Wr"] = "fin1"] /\ wRet' = "idle"
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, fgen, pbusy, pp>>
WrStop1 \* STOP: if a file is open, finish(item reason)
    == /\ pc["Wr"] = "stop1"
       /\ IF wOpen THEN (pc' = [pc EXCEPT !["Wr"] = "fin1"] /\ wRet' = "stop2")
          ELSE (pc' = [pc EXCEPT !["Wr"] = "stop2"] /\ UNCHANGED wRet)
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, fgen, pbusy, pp>>
WrFin1 \* finish: atomic_store(&s_on, false)
    == /\ pc["Wr"] = "fin1" /\ on' = FALSE /\ pc' = [pc EXCEPT !["Wr"] = "fin2"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrFin2 \* finish: fsync, close(fd)
    == /\ pc["Wr"] = "fin2" /\ fdOpen' = FALSE /\ wOpen' = FALSE /\ pc' = [pc EXCEPT !["Wr"] = "fin3"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrFin3 \* finish: under slr_files_lock, slr_files_set_busy(SLR_USER_REC, NULL)
    == /\ pc["Wr"] = "fin3" /\ busy' = FALSE /\ pc' = [pc EXCEPT !["Wr"] = wRet] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrStop2 \* STOP: clear s_stop_queued
    == /\ pc["Wr"] = "stop2" /\ stopQ' = FALSE /\ pc' = [pc EXCEPT !["Wr"] = "stop3"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrStop3 \* STOP: atomic_store(&s_done_ticket, item.ticket)
    == /\ pc["Wr"] = "stop3" /\ doneT' = wItemT /\ pc' = [pc EXCEPT !["Wr"] = "stop4"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
WrStop4 \* STOP: xSemaphoreGive(s_stop_sem)
    == /\ pc["Wr"] = "stop4" /\ sem' = (IF sem < 1 THEN sem + 1 ELSE sem) /\ pc' = [pc EXCEPT !["Wr"] = "idle"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>

\* ---- HTTP task: slr_rec_start (main/slr_rec.c start_locked, main/slr_rec.c:482), under s_ctl ----
HtBeginStart == /\ pc["Ht"] = "idle" /\ pc' = [pc EXCEPT !["Ht"] = "s1"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS1 \* xSemaphoreTake(s_ctl)
    == /\ pc["Ht"] = "s1" /\ ctl = "none" /\ ctl' = "Ht" /\ pc' = [pc EXCEPT !["Ht"] = "s2"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS2 \* if (!sd_card_is_mounted()) return ESP_ERR_NOT_FOUND
    == /\ pc["Ht"] = "s2"
       /\ IF sd = "M" THEN (pc' = [pc EXCEPT !["Ht"] = "s3"] /\ UNCHANGED ctl)
          ELSE (pc' = [pc EXCEPT !["Ht"] = "idle"] /\ ctl' = "none")
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS3 \* atomic_load(&s_stop_queued) -> ESP_ERR_INVALID_STATE (s_on is not tested: the busy slot covers it)
    == /\ pc["Ht"] = "s3"
       /\ IF ~stopQ THEN (pc' = [pc EXCEPT !["Ht"] = "s4"] /\ UNCHANGED ctl)
          ELSE (pc' = [pc EXCEPT !["Ht"] = "idle"] /\ ctl' = "none")
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS4 \* under slr_files_lock: user_busy(REC) || user_busy(PLAY) check, open(O_EXCL), set_busy (main/slr_rec.c:519). The refusals between that check and the open (an upload journal pending, sd_replace_pending main/slr_rec.c:521; the file exists or is in use) are not modelled: like HtS2's refusal, they only end the start
    == /\ pc["Ht"] = "s4"
       /\ IF ~busy /\ ~pbusy THEN (busy' = TRUE /\ fdOpen' = TRUE /\ pc' = [pc EXCEPT !["Ht"] = "s5"] /\ UNCHANGED ctl)
          ELSE (pc' = [pc EXCEPT !["Ht"] = "idle"] /\ ctl' = "none" /\ UNCHANGED <<busy, fdOpen, fgen, pbusy, pp>>)
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS5 \* atomic_fetch_add(&s_gen, 1)
    == /\ pc["Ht"] = "s5" /\ gen' = gen + 1 /\ fgen' = gen + 1 /\ pc' = [pc EXCEPT !["Ht"] = "s6"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, pbusy, pp>>
HtS6 \* xQueueSend(s_work, START) succeeds
    == /\ pc["Ht"] = "s6" /\ q' = Append(q, Item("START", 0, 0)) /\ pc' = [pc EXCEPT !["Ht"] = "s7"]
       /\ UNCHANGED <<sFree, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS6Fail \* the START send fails: close(fd), remove, clear the busy slot, release s_ctl
    == /\ pc["Ht"] = "s6" /\ fdOpen' = FALSE /\ busy' = FALSE /\ ctl' = "none"
       /\ pc' = [pc EXCEPT !["Ht"] = "idle"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
HtS7 \* atomic_store(&s_on, true), then xSemaphoreGive(s_ctl)
    == /\ pc["Ht"] = "s7" /\ on' = TRUE /\ ctl' = "none" /\ pc' = [pc EXCEPT !["Ht"] = "idle"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>

\* ---- slr_rec_stop_reason (main/slr_rec.c:592), by HTTP (also stop on layout change) or an unmounter ----
HtBeginStop == /\ pc["Ht"] = "idle" /\ pc' = [pc EXCEPT !["Ht"] = "t1"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
T1(a) \* xSemaphoreTake(s_ctl)
    == /\ pc[a] = "t1" /\ ctl = "none" /\ ctl' = a /\ pc' = [pc EXCEPT ![a] = "t2"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
T2(a) \* atomic_store(&s_on, false)
    == /\ pc[a] = "t2" /\ on' = FALSE /\ pc' = [pc EXCEPT ![a] = "t3"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
T3(a) \* under slr_files_lock: if (!slr_files_user_busy(REC)) return true
    == /\ pc[a] = "t3" /\ pc' = [pc EXCEPT ![a] = IF busy THEN "t4" ELSE "rt"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
T4(a) \* if (atomic_load(&s_stop_queued)) ticket = s_queued_ticket
    == /\ pc[a] = "t4"
       /\ IF stopQ THEN (myT' = [myT EXCEPT ![a] = qTicket] /\ pc' = [pc EXCEPT ![a] = "t6"])
          ELSE (pc' = [pc EXCEPT ![a] = "t5"] /\ UNCHANGED myT)
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, wItemT, wRet, fgen, pbusy, pp>>
T5(a) \* ticket = ++s_ticket; s_queued_ticket = ticket; atomic_store(&s_stop_queued, true)
    == /\ pc[a] = "t5" /\ ticket < MaxTicket
       /\ ticket' = ticket + 1 /\ qTicket' = ticket + 1 /\ stopQ' = TRUE
       /\ myT' = [myT EXCEPT ![a] = ticket + 1] /\ pc' = [pc EXCEPT ![a] = "t5b"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, wItemT, wRet, fgen, pbusy, pp>>
T5b(a) \* xQueueSend(s_work, STOP) succeeds
    == /\ pc[a] = "t5b" /\ q' = Append(q, Item("STOP", 0, myT[a])) /\ pc' = [pc EXCEPT ![a] = "t6"]
       /\ UNCHANGED <<sFree, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
T5bFail(a) \* the STOP send fails: clear s_stop_queued, return false
    == /\ pc[a] = "t5b" /\ stopQ' = FALSE /\ pc' = [pc EXCEPT ![a] = "rf"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
T6Done(a) \* loop top: atomic_load(&s_done_ticket) >= ticket -> true
    == /\ pc[a] = "t6" /\ doneT >= myT[a] /\ pc' = [pc EXCEPT ![a] = "rt"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
T6Take(a) \* xSemaphoreTake(s_stop_sem, remaining) returns with a give: loop again and compare the ticket
    == /\ pc[a] = "t6" /\ sem > 0 /\ sem' = sem - 1 /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, busy, fdOpen, wOpen, curGen, written, sd, ctl, pc, myT, wItemT, wRet, fgen, pbusy, pp>>
T6Timeout(a) \* 5 s passed: ESP_LOGW, return false
    == /\ pc[a] = "t6" /\ pc' = [pc EXCEPT ![a] = "rf"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
RetTrue(a) \* xSemaphoreGive(s_ctl) and return true
    == /\ pc[a] = "rt" /\ ctl' = "none" /\ \E nx \in (IF a = "Ht" THEN {"idle"} ELSE IF pp[a] = "ok" THEN {"unm", "unmF"} ELSE {"unmF"}) : pc' = [pc EXCEPT ![a] = nx]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>
RetFalse(a) \* xSemaphoreGive(s_ctl) and return false
    == /\ pc[a] = "rf" /\ ctl' = "none" /\ pc' = [pc EXCEPT ![a] = IF a = "Ht" THEN "idle" ELSE "unmF"]
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, myT, wItemT, wRet, fgen, pbusy, pp>>

\* ---- sd_card_unmount (main/sd_card.c:112) ----
U0(a) == /\ pc[a] = "idle" /\ pc' = [pc EXCEPT ![a] = "c1"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
U1(a) \* atomic_compare_exchange_strong(&s_state, SD_MOUNTED -> SD_CLOSING)
    == /\ pc[a] = "c1"
       /\ IF sd = "M" THEN (sd' = "C" /\ pc' = [pc EXCEPT ![a] = "p1"])
          ELSE (pc' = [pc EXCEPT ![a] = "c2"] /\ UNCHANGED sd)
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
U1P(a) \* bool p = slr_play_stop(): true once the player closed its file (it handles the STOP in order), false on its 5 s timeout
    == /\ pc[a] = "p1" /\ pc' = [pc EXCEPT ![a] = "t1"]
       /\ \/ (pbusy' = FALSE /\ pp' = [pp EXCEPT ![a] = "ok"])
          \/ (pbusy' = pbusy /\ pp' = [pp EXCEPT ![a] = "fail"])
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen>>
U2(a) \* second caller: waits while s_state == SD_CLOSING, then returns
    == /\ pc[a] = "c2" /\ sd # "C" /\ pc' = [pc EXCEPT ![a] = "done"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
U3(a) \* esp_vfs_fat_sdcard_unmount, s_state = SD_UNMOUNTED (after slr_play_stop and slr_rec_stop both returned true and the wait for s_users reached 0)
    == /\ pc[a] = "unm" /\ sd' = "U" /\ pc' = [pc EXCEPT ![a] = "done"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>
U3F \* slr_play_stop or slr_rec_stop returned false, or users still held the card after SD_USERS_WAIT_MS (the !u case; RetTrue may choose it): s_state = SD_UNMOUNTED, no unmount
    == \E a \in Unm : /\ pc[a] = "unmF" /\ sd' = "U" /\ pc' = [pc EXCEPT ![a] = "done"] /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, ctl, myT, wItemT, wRet, fgen, pbusy, pp>>

\* ---- player task (main/slr_play.c): abstract ----
PlStart \* START past the mounted check and the swap's REC re-check, under slr_files_lock: set_busy(PLAY). One task handles START and STOP in order.
    == /\ Pl /\ sd = "M" /\ ~busy /\ pbusy' = TRUE
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, pc, myT, wItemT, wRet, fgen, pp>>
PlEnd \* end(): close(fd), set_busy(PLAY, NULL) (natural end, demo, layout, an HTTP stop)
    == /\ Pl /\ pbusy /\ pbusy' = FALSE
       /\ UNCHANGED <<sFree, q, pushHeld, wHold, slotGen, pushGen, on, gen, stopQ, qTicket, ticket, doneT, sem, busy, fdOpen, wOpen, curGen, written, sd, ctl, pc, myT, wItemT, wRet, fgen, pp>>

Done == UNCHANGED vars

Next ==
    \/ AgOn \/ AgGen \/ AgDrop \/ AgTake \/ AgSend \/ AgSendFail
    \/ WrRecv \/ WrStart \/ WrFrame \/ WrErr \/ WrStop1 \/ WrFin1 \/ WrFin2 \/ WrFin3
    \/ WrStop2 \/ WrStop3 \/ WrStop4
    \/ HtBeginStart \/ HtS1 \/ HtS2 \/ HtS3 \/ HtS4 \/ HtS5 \/ HtS6 \/ HtS6Fail \/ HtS7
    \/ HtBeginStop
    \/ \E a \in Stoppers : T1(a) \/ T2(a) \/ T3(a) \/ T4(a) \/ T5(a) \/ T5b(a) \/ T5bFail(a)
                           \/ T6Done(a) \/ T6Take(a) \/ T6Timeout(a) \/ RetTrue(a) \/ RetFalse(a)
    \/ \E a \in Unm : U0(a) \/ U1(a) \/ U1P(a) \/ U2(a) \/ U3(a)
    \/ U3F
    \/ PlStart \/ PlEnd
    \/ Done

Spec == Init /\ [][Next]_vars

TypeOK == pc \in [Actors -> STRING]

HasStart == \E i \in 1..Len(q) : q[i].k = "START"
FramesOf(s) == Cardinality({i \in 1..Len(q) : q[i].k = "F" /\ q[i].s = s})

\* fgen: ghost, the gen bumped by the start that opened the file (never read by an action's guard)
\* (1) every FRAME written to a recording's file comes from a slot of that recording
Inv1 == \A p \in written : p[1] = p[2]
\* (2) each slot is in exactly one place
Inv2 == \A s \in Slots :
          (IF s \in sFree THEN 1 ELSE 0) + (IF pushHeld = s THEN 1 ELSE 0) + (IF wHold = s THEN 1 ELSE 0)
          + FramesOf(s) = 1
\* (3) a true return from slr_rec_stop: the file is closed and nothing of it is left to write
Inv3 == \A a \in Stoppers : pc[a] = "rt" => (~fdOpen /\ ~wOpen /\ ~HasStart)
\* (3t) on the timeout branch (false) the file may still be open: expected to be violated
Inv3t == \A a \in Stoppers : pc[a] = "rf" => ~fdOpen
\* (4) s_work never holds more than REC_SLOTS + 2 items
Inv4 == Len(q) <= Cap
\* (5) after sd_card_unmount's slr_play_stop and slr_rec_stop returned true, no recording or playback file is open and no START is queued
Inv5 == \A a \in Unm : pc[a] = "unm" => (~fdOpen /\ ~wOpen /\ ~HasStart /\ ~pbusy)
\* (6) recording and playback never both have a file marked busy
Inv6 == ~(busy /\ pbusy)

Constr == gen <= MaxGen /\ ticket <= MaxTicket
====
