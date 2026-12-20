---- MODULE Restart ----
\* Copyright (c) 2026 BlackShield LDA
\* SPDX-License-Identifier: Apache-2.0
\* Model of the restart owner http_restart_now (main/http_util.c) against the factory-reset
\* erase (config_factory_reset, main/config.c). Tasks: R, R2 (reboot tasks), B (button task,
\* http_restart_now(true)), F (the HTTP factory reset: stores s_erase, then a reboot task runs).
\* Mode "owner" is the code; the other constants select a broken variant (a mutant).
EXTENDS Naturals, FiniteSets

CONSTANTS
    Mode,        \* "owner" | "orig" (no exchange, the scheduled restart never erases)
    EraseStore,  \* "before" | "after": B's s_erase store against its exchange
    OwnerErase,  \* "flag" | "own": the owner erases per s_erase, or only for its own request
    Xchg,        \* "atomic" | "split": atomic_exchange, or a load then a store
    LoadAt       \* "after" | "before": the owner loads s_erase after / before sd_card_unmount

VARIABLES pc, erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen,
          needErase, anyReq

vars == <<pc, erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen,
          needErase, anyReq>>

Ts == {"R", "R2", "B", "F"}

Init == /\ pc = [t \in Ts |-> IF t = "F" THEN "pre" ELSE "start"]
        /\ erase = FALSE          \* s_erase
        /\ owned = FALSE          \* s_restart_owned
        /\ winners = {}           \* tasks whose exchange returned false
        /\ sstate = "MOUNTED"     \* sd_card.c s_state (Mode "orig" only)
        /\ eraseSt = "idle"       \* idle | running | done: inside nvs_flash_erase
        /\ restarted = FALSE
        /\ unmountDone = FALSE    \* the owner's sd_card_unmount has returned
        /\ dec = FALSE            \* the owner's loaded s_erase
        /\ seen = [t \in Ts |-> FALSE]
        /\ needErase = FALSE      \* ghost: an erase was requested before the unmount returned
        /\ anyReq = FALSE         \* ghost: an erase was requested at all

Entry == IF Mode = "orig" THEN "cas" ELSE IF Xchg = "atomic" THEN "xchg" ELSE "xload"
OwnerStart == IF LoadAt = "before" THEN "ld" ELSE "unm"
Go(t, p) == pc' = [pc EXCEPT ![t] = p]
Live == ~restarted

\* Request ghost of the button: its exchange step (or, Mode "orig", its first step).
ReqB(t) == /\ needErase' = IF t = "B" THEN (needErase \/ ~unmountDone) ELSE needErase
           /\ anyReq' = IF t = "B" THEN TRUE ELSE anyReq

\* main/button.c:76: http_restart_now(true); first line of http_restart_now (http_util.c)
StartB == /\ Live /\ pc["B"] = "start"
          /\ IF Mode = "orig" THEN ReqB("B") /\ UNCHANGED erase
             ELSE (IF EraseStore = "before" THEN erase' = TRUE ELSE UNCHANGED erase)
                  /\ UNCHANGED <<needErase, anyReq>>
          /\ Go("B", Entry)
          /\ UNCHANGED <<owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen>>

\* reboot_task -> http_restart_now(false): no store
StartR(t) == /\ Live /\ t \in {"R", "R2"} /\ pc[t] = "start"
             /\ Go(t, Entry)
             /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec,
                            seen, needErase, anyReq>>

\* http_schedule_factory_reset: atomic_store(&s_erase, true); request point of the HTTP reset
StartF == /\ Live /\ pc["F"] = "pre"
          /\ erase' = TRUE
          /\ needErase' = (needErase \/ ~unmountDone)
          /\ anyReq' = TRUE
          /\ Go("F", Entry)
          /\ UNCHANGED <<owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen>>

AfterX(t, won) == IF ~won THEN (IF t = "B" /\ EraseStore = "after" THEN "late" ELSE "park")
                  ELSE (IF t = "B" /\ EraseStore = "after" THEN "late" ELSE OwnerStart)

\* atomic_exchange(&s_restart_owned, true): http_util.c, first statement group of http_restart_now
XchgAtomic(t) == /\ Live /\ pc[t] = "xchg"
                 /\ owned' = TRUE
                 /\ winners' = IF owned THEN winners ELSE winners \cup {t}
                 /\ Go(t, AfterX(t, ~owned))
                 /\ ReqB(t)
                 /\ UNCHANGED <<erase, sstate, eraseSt, restarted, unmountDone, dec, seen>>

XLoad(t) == /\ Live /\ pc[t] = "xload"
            /\ seen' = [seen EXCEPT ![t] = owned]
            /\ Go(t, "xstore")
            /\ ReqB(t)
            /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec>>

XStore(t) == /\ Live /\ pc[t] = "xstore"
             /\ owned' = TRUE
             /\ winners' = IF seen[t] THEN winners ELSE winners \cup {t}
             /\ Go(t, AfterX(t, ~seen[t]))
             /\ UNCHANGED <<erase, sstate, eraseSt, restarted, unmountDone, dec, seen, needErase,
                            anyReq>>

\* Mutant (c) only: the store after the exchange
Late(t) == /\ Live /\ pc[t] = "late"
           /\ erase' = TRUE
           /\ Go(t, IF t \in winners THEN OwnerStart ELSE "park")
           /\ UNCHANGED <<owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen,
                          needErase, anyReq>>

\* sd_card_unmount() in http_restart_now: one abstract step (its own model is verify-sd-users)
Unm(t) == /\ Live /\ pc[t] = "unm"
          /\ unmountDone' = TRUE
          /\ Go(t, IF LoadAt = "before" THEN "br" ELSE "ld")
          /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, dec, seen, needErase,
                         anyReq>>

\* atomic_load(&s_erase)
Ld(t) == /\ Live /\ pc[t] = "ld"
         /\ dec' = IF OwnerErase = "flag" THEN erase ELSE (t = "B")
         /\ Go(t, IF LoadAt = "before" THEN "unm" ELSE "br")
         /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, unmountDone, seen,
                        needErase, anyReq>>

Br(t) == /\ Live /\ pc[t] = "br"
         /\ Go(t, IF dec THEN "eb" ELSE "rs")
         /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen,
                        needErase, anyReq>>

\* config_factory_reset() -> nvs_flash_erase(): two steps
EraseBegin(t) == /\ Live /\ pc[t] = "eb"
                 /\ eraseSt' = "running"
                 /\ Go(t, "ee")
                 /\ UNCHANGED <<erase, owned, winners, sstate, restarted, unmountDone, dec, seen,
                                needErase, anyReq>>

EraseEnd(t) == /\ Live /\ pc[t] = "ee"
               /\ eraseSt' = "done"
               /\ Go(t, "rs")
               /\ UNCHANGED <<erase, owned, winners, sstate, restarted, unmountDone, dec, seen,
                              needErase, anyReq>>

\* esp_restart(): the chip is gone, nothing runs after
Restart(t) == /\ Live /\ pc[t] = "rs"
              /\ restarted' = TRUE
              /\ Go(t, "end")
              /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, unmountDone, dec, seen,
                             needErase, anyReq>>

\* Mode "orig": sd_card_unmount's compare-exchange and the loser's wait (sd_card.c)
Cas(t) == /\ Live /\ pc[t] = "cas"
          /\ IF sstate = "MOUNTED" THEN sstate' = "CLOSING" /\ Go(t, "fin")
             ELSE UNCHANGED sstate /\ Go(t, "wait")
          /\ UNCHANGED <<erase, owned, winners, eraseSt, restarted, unmountDone, dec, seen,
                         needErase, anyReq>>

Fin(t) == /\ Live /\ pc[t] = "fin"
          /\ sstate' = "UNMOUNTED"
          /\ unmountDone' = TRUE
          /\ Go(t, "after")
          /\ UNCHANGED <<erase, owned, winners, eraseSt, restarted, dec, seen, needErase, anyReq>>

Wait(t) == /\ Live /\ pc[t] = "wait" /\ sstate # "CLOSING"
           /\ Go(t, "after")
           /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen,
                          needErase, anyReq>>

\* the button then erases, the scheduled restart does not
After(t) == /\ Live /\ pc[t] = "after"
            /\ Go(t, IF t = "B" THEN "eb" ELSE "rs")
            /\ UNCHANGED <<erase, owned, winners, sstate, eraseSt, restarted, unmountDone, dec, seen,
                           needErase, anyReq>>

Done == restarted /\ UNCHANGED vars

Next == \/ StartB \/ StartF \/ Done
        \/ \E t \in Ts : \/ StartR(t) \/ XchgAtomic(t) \/ XLoad(t) \/ XStore(t) \/ Late(t)
                         \/ Unm(t) \/ Ld(t) \/ Br(t) \/ EraseBegin(t) \/ EraseEnd(t)
                         \/ Restart(t) \/ Cas(t) \/ Fin(t) \/ Wait(t) \/ After(t)

Spec == Init /\ [][Next]_vars

NoCut == ~(restarted /\ eraseSt = "running")
Honoured == (restarted /\ needErase) => eraseSt = "done"
OneOwner == Cardinality(winners) <= 1
Strict == (restarted /\ anyReq) => eraseSt = "done"
====
