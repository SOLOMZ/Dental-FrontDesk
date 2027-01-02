# FrontDesk: where things are and how to change them

A dental front desk for the terminal: C11, SQLite, one code for Windows, Linux and macOS.
Works on computers with 2 GB of memory.

## How to work here

1. Find your job in the table below. Open that one file and search for the name in the
   third column (`grep -n NAME FILE`). Read that function, not the whole file.
2. The first comment of a file, or of its header `include/NAME.h`, says what it is for.
3. Make the smallest change. Use what is there; add no library and no new file unless you must.
4. Build and test (below). Say what failed, with its output.
5. What a person sees or types has changed? Then its page in [`docs/`](docs/README.md) too: keys and tabs `user-guide.md`,
   options, variables, files and tables `reference.md`.

Think briefly: which row is it, what does the function do now, what is the one change? Then make it.

## Where

Files in `parts/` belong to the file one folder up, which includes them one after the other: one
compilation, so everything is `static` and a part can use what stands in the parts before it. The list with
a line for each is in `src/tui/fd_tui.c`, `src/client/fd_agent.c`, `src/client/fd_doc.c`,
`src/storage/sqlite_store.c`. How it all fits together: [`docs/architecture.md`](docs/architecture.md).

| to change | open | search for |
|---|---|---|
| how a visit is booked, double booking, the 48-hour stop | `src/core/fd_domain.c` | `fd_schedule_book`, `fd_preauth_stop_due` |
| which status may follow which (visit, insurance, referral) | `src/core/fd_domain.c` | `VISIT_NEXT`, `INS_NEXT`, `REF_NEXT` |
| the morning list of problems (F2) | `src/core/fd_domain.c` | `fd_build_morning_queue` |
| a table or column of the database | `src/storage/sqlite_store.c` | `MIGRATE` (add at the end, never edit an old entry) |
| reading and saving records, transactions | `src/storage/parts/store_records.c` | `TABLE_OF`, `fd_txn_begin` |
| the audit log | `src/storage/parts/store_records.c` | `fd_audit_append`, `fd_audit_verify_chain` |
| what the agent's SQL may read | `src/storage/parts/store_query.c` | `CONTACT`, `fd_store_query` |
| opening the file, stock, rooms | `src/storage/parts/store_open.c` | `fd_stock_list` |
| backups, restoring, bringing a copy in | `src/storage/parts/store_copies.c` | `fd_store_backup`, `fd_store_import` |
| sign-in with PIN and phone, the wait after a wrong PIN | `src/storage/parts/store_people.c` | `fd_staff_sign`, `fd_staff_wait` |
| deleting everything, and all that guards it | `src/storage/parts/store_people.c` | `fd_nuke` |
| encryption of the database, recovery code | `src/storage/fd_vault.c` | `fd_vault_` |
| the packed copy `.fdz`, its compression | `src/storage/fd_vault.c` | `fd_vault_pack`, `squeeze` |
| what the agent is told (its instructions) | `src/client/parts/agent_prompt.c` | `k_system`, `k_rules`, `k_schema` |
| which call belongs to which request ("somebody paid" -> ...) | `src/client/parts/agent_prompt.c` | `ASKED` (one entry is enough) |
| what an outside AI may see | `src/client/parts/agent_ops.c` | `few_op`, `few_result` |
| what an outside AI is told | `src/client/parts/agent_prompt.c` | `k_few_system` |
| an operation of the agent on plain tables (money, tasks, stock) | `src/client/parts/agent_ops.c` | `k_sql` (one entry is enough) |
| an operation of the agent with rules (insurance, perio) | `src/client/parts/agent_ops.c` | `k_domain_help`, `op_domain` |
| a short word of the trade ("exo"), its procedure code, its specialty | `src/client/parts/agent_words.c` | `WORD` (one line is enough) |
| what is looked up and filled in before a small model is asked | `src/client/parts/agent_check.c` | `say_lines`, `look_first` |
| finding a name with a slip in it | `src/storage/parts/store_open.c` | `near_sql` |
| how a patient's name becomes a number | `src/client/parts/agent_who.c` | `aim` |
| the agent's reports and look-ups | `src/client/parts/agent_query.c` | `run_query`, `run_patient`, `run_day` |
| the agent's backup, which needs the clinic's password | `src/client/parts/agent_loop.c` | `run_backup`, `alone` |
| the window for that password | `src/tui/parts/safety.c` | `backup_box`, `backup_go` |
| the check of what a small model wants to save against the user's words | `src/client/parts/agent_loop.c` | `op_doubt` |
| the agent's plan, approval, running its calls | `src/client/parts/agent_loop.c` | `plan_calls`, `must_ask`, `call_run` |
| the agent's loop, retries | `src/client/parts/agent_helpers.c` | `fd_agent_feed` |
| the conversation: what another model hears of it, `/resume` | `src/client/parts/agent_talk.c` | `turn_end`, `talk_tell`, `fd_agent_switch` |
| making a long conversation shorter | `src/client/parts/agent_talk.c` | `shrink`, `fold_begin` |
| `/history`, `/memory`, `/forget`; who "she" is | `src/client/parts/agent_check.c` | `about_talks`, `says_her` |
| where conversations and the memory are kept | `src/storage/parts/store_query.c` | `fd_talk_add`, `fd_memory_list` |
| automated tasks: when one begins, and what ends it | `src/tui/parts/auto.c` | `auto_tick`, `auto_over` |
| automated tasks: which one is due, and when next | `src/storage/parts/store_records.c` | `fd_auto_take`, `fd_auto_next` |
| settings of the agent, ready-made tasks, prices | `src/client/parts/agent_setup.c` | `fd_agent_cfg_load` |
| how long a local model thinks, its options | `src/client/fd_llm.c` | `k_recipe`, `fd_llm_think` |
| starting the built-in model | `src/client/fd_llm.c` | `spawn` |
| adding, changing, moving, deleting patients and visits | `src/client/fd_chat.c` | `fd_chat_op` (reads), `fd_chat_apply` (does) |
| internet, answers that stream in, the kill switch | `src/client/fd_net.c` | `fd_net_` |
| starting a program of ours beside this one, ending one | `src/client/fd_net.c` | `fd_helper`, `fd_kill` |
| text messages, insurance checks | `src/client/fd_send.c` | `fd_sms_send`, `fd_ins_ask` |
| the agent's files: read, find, edit, write | `src/client/fd_work.c` | `fd_work_read`, `fd_work_draft` |
| Word, Excel, PDF: which is which | `src/client/fd_doc.c` | `fd_doc_` |
| the text of Word and Excel files | `src/client/parts/doc_office.c` | `excel`, `sheet` |
| the text of old .doc and .xls files | `src/client/parts/doc_office97.c` | `old_word` |
| the text of PDF files | `src/client/parts/doc_pdf.c` | `pdf`, `page` |
| dictation, speech to text | `src/client/fd_voice.c` | `fd_voice_` |
| X-rays: starting an engine, what a finding leads to | `src/client/fd_clinical.c` | `CLIN_MAP`, `fd_clinical_poll` |
| X-rays on the processor | `src/client/fd_dentcpu.c` | `fd_dentcpu_` |
| the board, calendar, alerts, referrals, X-ray, stock on the screen | `src/tui/parts/screens.c` | `draw_main_board`, `draw_main_grid`, `draw_stock_view` |
| the agent's tab on the screen | `src/tui/parts/chat_view.c` | `draw_chat_view` |
| the periodontal chart on the screen | `src/tui/parts/perio.c` | `draw_perio_view` |
| the settings of the agent (F7, O) | `src/tui/parts/models.c` | `draw_config_modal`, `config_help` |
| what a key does | `src/tui/parts/keys.c` | `view_key`, `tui_key_byte` |
| an entry of the list of actions (A) | `src/tui/parts/actions.c` | `ACT`, `act_fill` |
| a line of the Settings tab, of the companion's panel | `src/tui/parts/settings.c` | `SET_ROW`, `BUDDY_ROW`, `row_key` |
| colours of the themes | `src/tui/parts/state.c` | `g_pal` |
| that text can be read in colours of one's own | `src/tui/parts/actions.c` | `pal_ok` |
| where one's own PIN is asked for again | `src/tui/parts/actions.c` | `own_ok` |
| a form | `src/tui/parts/forms.c` | `draw_form`, `form_set`, `form_own` |
| what saving a form does | `src/tui/parts/saving.c` | `form_local` |
| a menu or a list | `src/tui/parts/tables.c` | `menu_open` |
| starting, waiting for keys, ending | `src/tui/fd_tui.c` | `live`, `main` |
| the 3D companion, her blink, her colours | `src/tui/fd_ascii.c` | `blink`, `fd_ascii_set_look` |
| Arabic texts | `src/core/fd_lang_ar.h` | `{ "LOW"` (one line for each English text) |
| other computers of the clinic: records | `src/net/fd_server.c` | `apply_command` |
| other computers of the clinic: who may in | `src/net/fd_server.c` | `hello` |
| other computers of the clinic: the model | `src/net/fd_host.c` | `main` |
| the terminal program of the agent | `src/client/fd_chat_app.c` | `command`, `run` |
| what is built, and from what | `Makefile` | `test:`, `bundle:` |
| what GitHub builds and tests | `.github/workflows/build.yml` | `linux:`, `windows:` |

Tests are in `tests/test_PART.c`, one part for each area: domain, chat, agent, work, clinical,
vault, safety, send, host, tui, ascii, lan.

## Build and test

On Windows inside the MSYS2 shell (`C:\msys64\usr\bin\bash.exe -lc "..."`), elsewhere in any shell:

    make -j8                 # everything
    make -j8 -O test         # all tests, about a minute and a half
    make KEEP=1 fd_test && mkdir -p build/run && ./fd_test agent     # one part

## Rules

- `FdStatus` comes back from what can fail; `FD_OK` is good. Do not ignore it.
- Every text on the screen goes through `T("...")` and needs its Arabic line. `make check-lang` finds the missing ones.
- Changes to records happen between `fd_txn_begin` and `fd_txn_commit`, and leave a line in the audit log.
- Money is whole cents (`*_cents`), times are UTC seconds (`*_utc`).
- Never put demo data or a test into the clinic's own database: `make seed` writes demo.db, tests write to build/run.
- Nothing is sent to anybody unless a person starts it.
- A new branch, loop or parser gets one `CHECK(...)` in its test part. Do not weaken a test to make it pass.
- Warnings are errors. Lines have up to about 120 characters.
