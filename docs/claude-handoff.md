# Claude handoff: Open400i

Updated: 2026-12-05 (message queues)

Paste the prompt below into Claude after giving it access to this repository.
The current working directory is `/home/mihai/projects/open400`.

---

## Continuation prompt

Continue the existing Open400i project in `/home/mihai/projects/open400`.
Inspect the repository and `docs/plan.md` before choosing work. Preserve all
existing files and uncommitted changes; this workspace contains substantial
prototype implementation that must not be reset or reverted.

### Goal and guardrails

Open400i is an independent, open-source AS/400-inspired learning environment
for QEMU's PPC64 `pseries` machine. Build familiar learning workflows with
original code and documented behavior. Do not copy IBM proprietary OS code,
program objects, or undocumented internals. The long-term language goal is
source portability for a documented RPG and COBOL subset: compile source
separately with open-source tools here and IBM's licensed compiler on IBM i.
Do not claim binary compatibility or full IBM i behavior.

Work autonomously on the next bounded implementation step in the plan. Add
useful code comments and update the README and plan when behavior changes.
Run the relevant checks in QEMU and host models, fix failures, and report exact
results and remaining limits. Do not claim the whole OS is complete.

### Current implementation

The guest boots under QEMU pSeries and has early kernel, memory, timer, vSCSI,
ELF loading, and MI syscall prototypes. It supports sequential user programs,
persistent objects, training profiles with administration, password checks,
object ownership and public/group read permissions, and an authenticated text
command loop.

Current console commands:

- `CRTLIB name`, `WRKLIB`, `DLTLIB name` (empty libraries only)
- `CRTOBJ library/name text`, `DSPOBJ library/name`, `WRKOBJ [*ALL]`,
  `DLTOBJ library/name`, `CHGOBJOWN library/name profile`
- `SBMJOB <catalog-name|number>`, `WRKJOBQ`, `RUNJOB`,
  `HLDJOB id`, `RLSJOB id`, `ENDJOB id` (pending jobs only),
  `SBMJOB SCRIPT library/name` (command-script job)
- `SNDMSG TOUSR(profile|*ALL) text`, `DSPMSG`, `CLRMSGQ`
- `WRKJOBH`, `DSPJOB [job-id]`, `CHGPWD`, `HELP`, `SIGNOFF`
- `WRKUSRPRF` (anyone), and for security administrators:
  `CRTUSRPRF name [GROUP n] [SECADM]`, `CHGUSRPRF name RESETPWD|ENABLE|DISABLE`,
  `DLTUSRPRF name [DLTOBJ | CHGOWN profile]`

Jobs: `SBMJOB` persists up to four pending jobs per profile, `RUNJOB` runs the
oldest ready (not held) job synchronously, recovery is at least once, and four
completed logs per profile are retained.

### Latest addition: date fields and date arithmetic (2026-12-06)

- `kernel/record_file.c`: `open400i_date_parse()` / `open400i_date_format()`
  (days since 0001-01-01, civil-calendar arithmetic; declared in
  `include/open400i.h`); field type `L` (length 10) in
  `record_file_fields_ok()` and `record_file_check_fields()`.
- `kernel/kernel.c`: `pf_parse_fields()` takes `name:L`; `pf_values()`
  maps `*CURRENT` to today's date; `pf_fill_record()` now runs
  `pf_check_numbers()` after `VALUES()` too (dates were accepted unchecked
  there at first; the QEMU check caught it). Script functions `%DAYS` and
  `%ADDDAYS` (`script_is_date_function()`, `script_parse_date_function()`).
- `include/open400i_record.h`: `set_text` also writes `L` fields.
- Tests: record model codes 23-29 (every day 0001-01-01..9999-12-31
  round-trips; leap years; L field checks); new target `check-dates`.

### Earlier addition: exception handlers for every vector (2026-12-06)

- `kernel/syscall.S`: handlers for 0x200 (code 2), 0x380 (0xA), 0x480
  (0xB), 0x800 (8), 0xD00 (0xD), 0xF20 (0xE), 0xF40 (0xF), 0xF60 (0xC), all
  through the common fault path, which now also saves LR in the frame's
  gpr[27] slot. Found by trying it: a segment miss hung the system, and
  vector/VSX instructions ran firmware leftovers at 0xF20/0xF40 (reported
  as an illegal instruction in supervisor state).
- `kernel/user.c`: `install_vector_pair()` (both the 0x0 and 0x400000
  locations; explicit calls, no table of function addresses);
  `open400i_exception_context_install()` (vectors plus SPRG0/2/3 with a
  static 8 KiB exception stack), called at boot after the timer test and
  after every program run; `open400i_program_exception_dispatch()` calls
  `kernel_exception_stop()` for SRR1 without PR: report and spin forever.
  `report_user_fault()` has words for the new codes.
- `apps/mi/fault.c` modes `trap`, `fp` (does not fault: FP is on), `vector`,
  `vsx`, `far` (0x30000000), `farjump` (0x7000000000000000).
- Test: `check-exceptions` (4 boots; boots 2-3 use
  `build/open400i-testhooks.elf`, kernel.c built with
  `-DOPEN400I_TEST_HOOKS`, whose console has `TESTKEXC TRAP|ILLEGAL`;
  `qemu_console_check.py --stop-marker TEXT` ends a run on TEXT). Removing
  the boot-time install makes boot 2 fail (checked).
- Full regression, now 42 targets (adds check-exceptions), passed on
  2026-12-06 in 18m19s (rc=0, every QEMU log shows "Timer interrupt OK").

### Earlier addition: crash-point test and leftover fix (2026-12-06)

- `tests/object_store_compaction.c` `verify_crash_points()` (return code
  27): snapshot a nearly full bank, run 14 puts/deletes that compact, then
  for every write k (about 246) and both modes (write k lands, or is torn)
  cut power after k, remount, and require the state after the last
  successful op or the one in flight; then a new put, a remount returning
  0 (clean tail) and a read. The model has `crash_from`.
- Bug it found: data before header means a crashed append leaves non-blank
  sectors past a blank tail; the next appends' commits sat right before
  them, so every later mount reported a torn tail, and a crafted value
  could in principle be replayed as a record. Fix in
  `kernel/object_store.c`: `crash_leftover_end` (mounted tail + 35
  sectors); appends whose commit ends before it write the end marker too.
  `verify_block_batches` now expects 35 sector writes for the first put.
- Full regression (41 targets) passed with the fix on 2026-12-06.

### Earlier addition: message IDs for failures (2026-12-06)

- `kernel/kernel.c` top: `OPEN400I_MSG_*` classes, `failure_message_id`,
  `console_failure(id, text)`, `console_failure_result(rc, text)` (class
  from a store code), `message_id_format()`. Failure messages were converted
  with a classifier script (keyword rules plus overrides; warnings and
  success notes left alone); "failed or access denied" sites with a result
  code use `console_failure_result`.
- `script_run_body()` clears `failure_message_id` per step; a failed step
  with no class gets OPN0001 (OPN0003 for CALL). The MONMSG loop tries
  consecutive MONMSG steps (`script_monitor_match()`), skips the rest after
  a match, prints `Message OPNnnnn monitored/not monitored`.
  `script_last_message_id` feeds `RCVMSG MSGID(&v)`; CALL SCRIPT saves and
  restores it and turns a stopped called script into OPN0003.
- `DSPMSGD` (console) lists the IDs. Test: `check-message-id`.
- New classes: add a `#define`, the DSPMSGD line, and the docs table
  (docs/script-language.md "Message IDs").
- Full regression, now 41 targets (adds check-message-id), passed on
  2026-12-06 in 17m37s (rc=0, every QEMU log shows "Timer interrupt OK").

### Earlier addition: multi-block disk I/O (2026-12-06)

- `kernel/vscsi.c`: `submit_rw10_blocks()` (1-8 blocks, one DMA page;
  CDB bytes 7-8, descriptor length blocks*512). `vscsi_store_read_blocks()`
  and `vscsi_store_write_blocks()` (count limit `VSCSI_STORE_MAX_BLOCKS` in
  `include/open400i.h`); the single-sector calls wrap them.
  `vscsi_load_program()` loads a page per command. `vscsi_store_counts()`
  feeds `DSPSYSSTS` (`Disk reads:` / `Disk writes:`).
- `kernel/object_store.c`: `block_buffer`, `batch_blocks()`, `read_value()`
  (get and compaction), replay hashes batches, append writes data in
  batches; header, end marker, commit and selectors unchanged.
- Tests: model `verify_block_batches()` (return code 26; command counts,
  sizes around batch edges, a failure inside the third data command; the
  model counts writes per sector so faults can land mid-command). Mutations
  checked: no clamp on the last batch (caught), limit 1 (caught).
  `check-backup-restore` greps row 40 and needs read sectors > commands.
- Full regression (40 targets) passed with it on 2026-12-06 (17m28s).

### Earlier addition: save files (2026-12-06)

- `kernel/kernel.c` `command_save_restore()` (record_file_command 16-18:
  SAVLIB, RSTLIB, DSPSAVF; so also script steps), `savf_load()` checks the
  format (`O4SF0001`, see `docs/storage-formats.md`). RSTLIB creates a
  missing target library, refuses one owned by someone else, and sets
  public/group flags only where they differ (each change rewrites the
  value in the log).
- Test: `check-save-restore` (two boots; a 3-job DOFOR build makes an
  18 KB library that does not fit). Scripts stop at 256 steps, so a DOFOR
  loop of 3 steps per pass gets about 80 passes.
- Full regression, now 40 targets (adds check-save-restore), passed on
  2026-12-06; every QEMU log shows "Timer interrupt OK".

### Earlier addition: storage-error recovery (2026-12-06)

- `kernel/object_store.c`: `store_usable()` replaces the latched
  `store_failed` check in every public call (and at the top of
  `put_internal()`); after a failure it calls `object_store_init()` again,
  keeping `active_job_group_id`, and counts `object_store_recoveries()`.
  `append_record()` and `compact_store()` keep the plain check.
- `DSPSYSSTS` prints `Storage recoveries: N`.
- Tests: `verify_storage_recovery()` (return code 25: torn data, header and
  commit writes; a device that refuses all writes still serves reads; a
  failure inside compaction keeps the old bank). New target
  `check-storage-error`: QEMU `blkdebug` fails the write at
  `object_backup.py tail` + 1 (the sign-on audit record's data sector), and
  the following commands work. Both fail with recovery disabled (checked).
- `tools/object_backup.py tail IMAGE` prints the log's end LBA.
- Full regression, now 39 targets (adds check-storage-error), passed on
  2026-12-06 in 16m46s; every QEMU log shows "Timer interrupt OK".

### Earlier addition: record fields for MI programs (2026-12-06)

- MI call 20 `OPEN400I_SYS_RECORD_DESCRIBE` (`record_file_describe_as()` in
  `kernel/record_file.c`, dispatched in `kernel/user.c`), header-only
  helpers in `include/open400i_record.h`, test program
  `apps/mi/record_fields.c` (catalog name `recfld`, run at the end of the
  `qemu-pf-fields` boot in `check-record-file`).
- Kernel bug found on the way: `open400i_syscall_vector_handler` did not
  save the program's CR, so compiled code that kept a comparison in cr7
  across a call misbehaved (the helper loop printed empty fields). The
  handler now saves CR in the frame's gpr[28] slot (offset 224) and
  restores it before `rfid`; `open400i_user_enter`/`open400i_user_resume`
  also save and restore the kernel's own CR (cr2-cr4 are nonvolatile).
  `condition_register_kept()` in `record_fields.c` sets every CR field,
  makes call 20, and checks cr1-cr7; it fails on the old handler (checked).
- Full regression (38 targets) passed on 2026-12-06 in 16m22s; every QEMU
  log shows "Timer interrupt OK".

### Earlier change: 16 KiB objects (2026-12-06)

- `OPEN400I_OBJECT_MAX_BYTES` is 16384 (was 4096); `SELECTOR_FORMAT` is 3,
  so a pre-change kernel refuses the disk instead of treating a >4 KiB
  record as a torn tail. Formats 1 and 2 are rewritten as 3 at mount.
- Record-file and data-queue capacities follow the constant, so the
  `room for N` expectations in `check-record-file` and `check-data-queue`
  and the model tests changed (record model: keys now start at 'C' so the
  bigger fill does not hit the test's own "BBB" key).
- `tools/object_backup.py` and `tools/inject_torn_object_tail.py` accept
  16 KiB values; restore writes a format 3 selector.
- Tests: `verify_large_values()` (return code 24; 119 values of 16 KiB fit
  in one bank, the 120th gets -28 and nothing kept changes);
  `check-backup-restore` builds a 5751-byte object with a DOFOR script and
  restores it. Full regression (38 targets) passed on 2026-12-06 in
  16m19s; every QEMU log shows "Timer interrupt OK".

### Earlier addition: inquiry messages (2026-12-06)

- `kernel/kernel.c`: `script_send_user_message()` (SNDUSRMSG, dispatched in
  `script_execute()` before substitution, like RCVDTAQ) and
  `console_read_reply()` (accepts an empty line). The reply is stored with
  `script_store_keyword()`, which already refuses wrong types and lengths;
  on refusal the question is asked again.
- `tools/qemu_console_check.py`: `Reply: ` is a prompt marker, and the
  token `<ENTER>` sends an empty line.
- Test: `check-inquiry` (one boot). Full regression, now 38 targets, passed
  on 2026-12-06 in 16m16s; every QEMU log shows "Timer interrupt OK".

### Earlier milestone: authorization lists (2026-12-06)

- `kernel/object_store.c` section "Authorization lists": `SYSTEM/AUTL`
  (`O4AL0001`, up to 8 lists x 16 entries), `autl_load()` runs before
  `private_load()`. An object's link is a `SYSTEM/PRVAUT` entry with level 3
  whose user ID is the list ID; `private_level()` takes the higher of the
  direct grant and the list entry. `object_store_autl_create()` on a damaged
  table drops every level-3 link first (found in review: otherwise a new
  list reusing ID 1 inherited the old list's objects).
  `object_store_revoke_user()` also clears list entries.
- `kernel/kernel.c`: `command_authorization_list()` (record_file_command
  11-15), the `AUTL(name)` / `AUTL` form in `command_object_authority`,
  `DSPOBJAUT` line "Authorization list: NAME", audit events 18-22.
- Tests: `verify_authorization_lists()` (return code 23) in
  `tests/object_store_compaction.c`; boots 10-12 and extra 9b checks in
  `check-object-authority`.
- `RVKOBJAUT obj AUTL` always means the list, so `profile_store_create()`
  refuses the profile name `AUTL` (-22; model test in
  `tests/profile_store_model.c`).

### Earlier milestone: record-file fields (2026-12-06)

- `kernel/record_file.c`: format `O4PF0003` (header 24 + 12 per field);
  `record_file_fields_ok()`, `record_file_start_fields()`,
  `record_file_field_count()/field()/find_field()`,
  `record_file_check_fields()` (also enforced by the MI add/update calls,
  which return -22 for a bad number field).
- `kernel/kernel.c`: `pf_parse_fields()` (CRTPF FIELDS/KEYFLD),
  `pf_values()` and `pf_fill_record()` (ADDRCD/CHGRCD VALUES, number
  checks), DSPFFD (record_file_command 10), `RTVRCD ... FIELD()`.
- Fix found on the way: `script_store_keyword()` let RTVRCD/RTVJOBA/RTVTIME
  put text into a `*DEC`/`*LGL` variable; it now refuses (job stops) and
  lets a leading '-' fall outside a `*DEC` LEN.
- Tests: model checks 17-22 in `tests/record_file_model.c`, boot
  `qemu-pf-fields` in `check-record-file`.
- Full regression (37 targets) passed on 2026-12-06; every QEMU log shows
  "Timer interrupt OK".

### Earlier addition: user-fault check (2026-12-06)

- Review pass found no test for crashing programs. New
  `apps/mi/fault.c` (`FAULT_PROGRAM`, catalog `fault`, mode from its first
  parameter) and `check-user-fault` (one boot, 9 faults including one in a
  script with MONMSG). All eight kinds were already recovered correctly;
  `report_user_fault()` in `kernel/user.c` now adds a plain-language
  "Program ended: ..." line (DAR only for vectors 3/6, the PC for 4).
- Full regression, now 37 targets (adds check-user-fault), passed on
  2026-12-06; every QEMU log shows "Timer interrupt OK".

### Earlier milestone: private object authorities (2026-12-06)

- `kernel/object_store.c` section "Private authorities": in-memory table
  loaded from `SYSTEM/PRVAUT` at the end of `object_store_init()`
  (`private_load()` drops grants for missing objects; a damaged table
  grants nothing). `private_level()` is consulted in `object_store_get_as`,
  `object_store_list_as` (both loops) and `put_internal` (level 2 to
  replace). `object_store_delete_as` removes an object's grants before the
  DELETE record; `put_internal` also clears leftovers when it creates a
  name. API: `object_store_set_private/get_private/revoke_user/
  private_count` in `include/open400i.h`.
- `kernel/kernel.c`: `command_object_authority` accepts a profile name,
  audit events 16 GRTPRVAUT / 17 RVKPRVAUT, `DSPOBJAUT` lists grants,
  `DLTUSRPRF` calls `object_store_revoke_user()` before deleting the
  profile entry.
- Tests: `verify_private_authority()` in `tests/object_store_compaction.c`
  (mutation-checked: removing the read/replace check, the mount pruning,
  or its rewrite makes it fail); `check-object-authority` boots 6-9b.
- Full regression (36 targets) passed on 2026-12-06 in 15m02s; every QEMU
  log shows "Timer interrupt OK".

### Earlier milestone: keyed data queues (2026-12-06)

- `kernel/data_queue.c`: magic `O4DQ0002` with the key length in the upper
  16 bits of the MAXLEN word; `data_queue_create_keyed_as()`,
  `data_queue_receive_key_as()` (order codes `OPEN400I_DTAQ_KEY_*` in the
  ABI header), `data_queue_keylen()`. The old functions wrap the new ones.
- MI call 11 reads `r7` (key) and `r8` (length | order << 8) in
  `kernel/user.c`; `open400i_dtaq_receive_key()` in the ABI header.
- `kernel/kernel.c`: CRTDTAQ `KEYLEN()`, DSPDTAQ shows it, `dq_report()`
  handles -61/-22, `script_receive_data_queue()` parses `KEY()` (with
  substitution) and `ORDER()`.
- New `apps/mi/dtaq_keyed.c` (`DTAQ_KEYED`, catalog `dqkey`); fourth boot
  in `check-data-queue`; model checks 17-28.
- Full regression (36 targets) passed on 2026-12-06 in 14m30s; every QEMU
  log shows "Timer interrupt OK".

### Earlier milestone: program results / RTNVAL (2026-12-06)

- MI call 19 `OPEN400I_SYS_SET_RESULT` / `open400i_set_result()`; storage
  `user_result` in `kernel/user.c`, reset by `user_program_run()`, read by
  `user_program_result()` (-1 when none was set).
- `call_prepare(arguments, name, result_var)` also parses `RTNVAL(&v)`
  (scripts pass a 16-byte buffer, the console passes 0 and rejects it).
  `script_call()` stores the result with `script_store_reference()` before
  checking the exit status; only `*CHAR` variables are accepted.
- `script_substitute()` leaves `RTNVAL(&name)` alone.
- The console run path prints `Program result: text` after the exit status.
- `apps/mi/show_parms.c` sets "N:first-parameter" and checks that 33 bytes
  are refused; `check-call-parm` covers all of it.
- Full regression (36 targets) passed on 2026-12-06 in 16m23s; every QEMU
  log shows "Timer interrupt OK".

### Earlier milestone: program parameters (2026-12-06)

- `kernel/kernel.c` `call_prepare()` (before `script_call()`) splits
  `name [PARM(...)]`, handles quotes, and calls
  `user_program_add_parameter()`; the console CALL branch and
  `script_call()` use it. Parameters are cleared when the program is not
  found, and `user_program_run()` (now a wrapper around
  `user_program_run_once()`) clears them after every run, so RUNJOB and
  menu runs never see stale ones.
- `kernel/user.c`: parameter storage near `current_job_user_id`, syscall 18.
  ABI: `OPEN400I_SYS_PARAMETER`, `OPEN400I_PARAMETER_MAX(_BYTES)`,
  `open400i_parameter()`.
- New `apps/mi/show_parms.c` (`SHOW_PARMS`, catalog `parms`) and
  `check-call-parm` (one boot).
- Full regression, now 36 targets (adds check-call-parm), passed on
  2026-12-06 in 13m54s; every QEMU log shows "Timer interrupt OK".

### Earlier addition: RTVRCD KEYGT() (2026-12-06)

- `script_retrieve_record()` accepts exactly one of RRN(), KEY() or
  KEYGT(); KEYGT does its own scan (smallest live key above the value, any
  key when empty) and fails with "No higher key.". `check-record-file`
  boot 3 runs DEMO/WALK (a DOFOR loop) after `recio` and expects
  `walk=A001 anvil|walk=B002 bolts v2|` in that order.
- Full regression (35 targets) passed on 2026-12-06 in 13m37s; every QEMU
  log shows "Timer interrupt OK".

### Latest milestone: record-file syscalls (2026-12-06)

- New `kernel/record_file.c` owns the format (`record_file_load_as`,
  `_save_as`, `_start`, `_capacity`, `_slot`, `_key_compare`, `_find_key`)
  and the syscall operations (`_read_as`, `_read_key_as`, `_add_as`). The
  loaded file is the global `struct open400i_record_file record_file`
  (open400i.h). In kernel.c the old `pf_*` names are now macros onto it
  (`pf_rcdlen` etc.), and `pf_load`/`pf_save` only add messages, so the
  command code is unchanged; `pf_header`/`PF_HEADER_*` are gone, and CRTPF
  calls `record_file_start()`.
- `include/open400i_abi.h`: `OPEN400I_RECORD_MAX_LENGTH`, syscalls 12-14
  and wrappers; `kernel/user.c` dispatches them (lengths capped at 128).
- Same day, second step: `record_file_read_next_as` (smallest key above
  the given one; O(n) scan per call), `record_file_update_as` and
  `record_file_delete_as`, syscalls 15-17 (`kernel/user.c` handles 12-17 in
  one block, which picks input/output registers per call). Model checks
  13-16; `record_io.c` walks the key order (RRNs 2,1,3), updates RRN 1,
  deletes RRN 3, and `check-record-file` expects "2 records, 1 deleted".
- New `apps/mi/record_io.c` (`RECORD_IO`, catalog `recio`), run in
  `check-record-file` boot 3 after `CRTPF DEMO/PLAIN RCDLEN(5)`; new
  `tests/record_file_model.c` (`check-record-file-model`, 16 checks).
- Full regression, now 35 targets (adds check-record-file-model), passed on
  2026-12-06 in 13m41s, and again after calls 15-17 in 13m42s; every QEMU
  log shows "Timer interrupt OK".

### Earlier milestone: data queue syscalls and an ELF page fix (2026-12-06)

- New `kernel/data_queue.c` owns the queue format and logic
  (`data_queue_load/create/send/receive/clear_as`, accessors, and
  `data_queue_failed_saving()`); errors are negative codes listed at the
  top of the file. `kernel/kernel.c` keeps only console/script wording:
  `dq_report()`, `command_data_queue()` and `script_receive_data_queue()`
  (which now receives straight into the variable, capacity = its LEN, so a
  too-long entry stays on the queue). `OBJECTS` gains data_queue.o.
- `include/open400i_abi.h`: `OPEN400I_DATA_QUEUE_MAX_ENTRY`,
  `OPEN400I_SYS_DTAQ_SEND` (10) / `_RECEIVE` (11) and inline wrappers;
  `kernel/user.c` dispatches them (receive capacity clamped to 128).
- Real bug found: `apps/mi/user.ld` let `.data` start in the text
  segment's last 4 KiB page, which `mmu_map_user_range()` mapped
  read-only, so the first store to initialised data faulted (DSISR
  0x0A000000). Fixed by `. = ALIGN(4096)` before `.data`, and
  `load_program_elf()` now returns 9 when two segments share a page.
  `tests/mi_shared_page.ld` builds `$(SHARED_PAGE_PROGRAM)` with the old
  layout, and `check-data-queue` boot 3 expects code 0x109 for it.
- New `apps/mi/dtaq_worker.c` (`DTAQ_WORKER`, catalog name `dqwork`) and
  `tests/data_queue_model.c` (`check-data-queue-model`, 16 checks).
- Full regression, now 34 targets (the 33 plus check-data-queue-model),
  passed on 2026-12-06 in 13m34s; every QEMU log shows "Timer interrupt OK".

### Earlier milestone: data queues (2026-12-06)

- `kernel/kernel.c`, just before `command_record_file()`: `dq_*` helpers
  (`O4DQ0001`, 16-byte header, entries of 2 + MAXLEN bytes) and
  `command_data_queue(user, args, which)`. They share
  `object_display_buffer` with the record-file code. `record_file_command()`
  returns 6-9 for CRTDTAQ/SNDDTAQ/DSPDTAQ/CLRDTAQ and `command_record_file()`
  forwards which >= 6, so console and script dispatch needed no change.
  `script_receive_data_queue()` (RCVDTAQ) sits before RTVJOBA and is routed
  next to RTVRCD. Script variables hold at most 32 characters, so an entry
  longer than the variable's LEN (at most 32) fails to receive with "Value
  is longer than the variable." and stays on the queue.
- New `check-data-queue` (2 boots).
- Full regression, now 33 targets (adds check-password-expiry and
  check-data-queue to the 31), passed on 2026-12-06 in 13m24s; every QEMU
  log shows "Timer interrupt OK".

### Earlier addition: DSPUSRPRF (2026-12-06)

- `kernel/kernel.c`: `console_write_date()` and `command_display_profile()`
  next to `command_work_profiles()`; dispatched with `command_argument()`
  (which also matches the bare command). Checked in `check-password-expiry`
  boots 1 and 3.
- Full regression (32 targets) passed on 2026-12-06 in 13m01s; every QEMU
  log shows "Timer interrupt OK".

### Latest milestone: password expiry (2026-12-06)

- `struct open400i_user_profile.password_date` (YYYYMMDD, 0 unknown), saved
  at format 4 entry offset 72 (bytes 72-79 were always zero, so no format
  bump; v3 upgrades get 0). `profile_store_set_today()` feeds
  `store_password()`; `profile_store_record_signon(i, 1)` stamps an undated
  password (this can now write on a successful sign-on).
- `kernel/kernel.c`: SYSTEM/SETTINGS bytes 14-15 hold
  `password_rule_expire_days`. `date_day_number()`, `signon_set_today()`
  (called at every sign-on before the password prompt), and
  `signon_password_too_old()`, checked after authentication when the
  profile is not already flagged expired; it reuses
  `signon_replace_expired_password()`. CHGPWDRULE gains `EXPDAYS(0-366)`;
  the audit detail is days*100 + min*2 + digit.
- Tests: model checks 29-30; new `check-password-expiry` (5 boots,
  `-rtc base=` dates; the Makefile now defines `COMMA` for `$(call)`).
- Full regression, now 32 targets (the 31 listed earlier plus
  check-password-expiry), passed on 2026-12-06 in 13m07s; every QEMU log
  shows "Timer interrupt OK".

### Earlier milestone: configurable password rules (2026-12-06)

- `kernel/profile_store.c`: `profile_store_set_rules(min, digit)` and
  statics `rule_min_length`/`rule_need_digit`; `store_password()` returns
  `OPEN400I_PASSWORD_TOO_SHORT` (-1004) or `OPEN400I_PASSWORD_NO_DIGIT`
  (-1005) after the name check. The profile store does not persist them.
- `kernel/kernel.c`: `password_rule_min_length`/`password_rule_flags` live in
  SYSTEM/SETTINGS bytes 12 and 13 (`settings_load` validates and calls
  `profile_store_set_rules`; `settings_save` writes them).
  `command_display_password_rules()` (DSPPWDRULE) and
  `command_change_password_rules()` (CHGPWDRULE, admin, audit event 15
  CHGPWDRULE with detail min*2+digit). `console_report_password_rule()`
  explains the two new codes.
- Tests: model checks 27-28 (the table is full there, so check 27 deletes
  P8 first); `check-password-rules` boots 5-6.
- Full regression (31 targets) passed on 2026-12-06 in 12m20s,
  and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: keyed record files (2026-12-06)

- `kernel/kernel.c` record-file block: `pf_header` (16 or 20) and
  `pf_keylen` replace the fixed header; `pf_capacity()` depends on
  `pf_header`, so set it before calling. `pf_key_compare()`,
  `pf_find_key(slot, except)`. `O4PF0002` adds KEYLEN at offset 16.
  CRTPF parses `KEYLEN()`; ADDRCD/CHGRCD refuse duplicate keys (CHGRCD has
  already overwritten the buffer, but nothing is saved and every command
  reloads); DSPPFM prints in key order with an O(n^2) selection.
  `script_retrieve_record()` takes exactly one of RRN() or KEY(); KEY on an
  unkeyed file is a script error.
- `check-record-file` boot 3 adds DEMO/ITEM (two duplicate refusals, key
  order 2 then 1, bad KEYLEN usage) and a DEMO/LOOK script reading by key
  with a monitored miss.
- Full regression (31 targets) passed on 2026-12-06 in 12m03s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier fix: syscalls translate user-stack pointers (2026-12-06)

- Found while writing `apps/mi/record_reader.c`: numbers formatted in a
  stack buffer printed as blanks. Syscalls run with translation off; ELF
  segments are loaded at their virtual addresses, but the stack page is
  `page_alloc()`ed and mapped at 0x101FF000, so the kernel read and wrote
  physical 0x101FF000 instead. `OBJECT_GET`/`OBJECT_LIST` into a stack
  buffer therefore wrote over whatever was at that physical address.
  `object_reader.c` had always done that, and its check passed only because
  it printed the bytes back from the same wrong place.
- `kernel/user.c`: `user_stack_physical` and `user_to_kernel()`; every
  syscall that touches user memory (names, WRITE, PUT, GET, LIST) checks
  `in_guest_ram()` on the translated address and then uses it.
- `apps/mi/object_reader.c` now compares the value in the program (exit 4,
  "Object value did not reach the stack buffer"). Verified: with the old
  `user.c`, `make check-object-storage` fails with that message; with the
  fix it passes.
- New `apps/mi/record_reader.c` (`RECORD_READER`, catalog name `recread`)
  parses DEMO/CUST via OBJECT_GET and prints `RRN n: text`;
  `check-record-file` boot 3 calls it.
- Full regression (31 targets) passed on 2026-12-06 in 11m53s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier fix: damaged audit log tested (2026-12-06)

- `Makefile` `check-audit-log` boot 5: `tools/object_backup.py save`, the
  new test helper `tools/damage_backup_object.py` flips byte 8 of
  `SYSTEM/AUDIT`, `restore`, then a SECADM sign-on must print "Audit log
  damaged; starting a new one." exactly once and DSPAUDLOG must show
  LOG-RESET (seq 1) then SIGNON (seq 2).
- It found that the warning printed twice (the nested RESET call also saw
  the damaged log); `audit_record()` now prints it only from the outer call.
- The backup tool makes such damage tests easy for any kernel record.
- Full regression (31 targets) passed on 2026-12-06 in 11m57s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: host-side object backup/restore (2026-12-06)

- New `tools/object_backup.py` (save/list/restore). Its `replay()` mirrors
  `object_store_init()`: selector formats 1-2, highest valid generation,
  record versions 1-4 and their checks, FNV over the header (bytes 24-27
  cleared) then data sectors, commit sector, sequence = previous + 1 from 0.
  If the kernel's replay rules change, change this too.
- `restore` zeroes LBA 16380 to the end of bank 1, writes v4 records into
  bank 0 and selector slot 0 (format 2, generation 1). It refuses more than
  128 objects or more than one bank.
- `Makefile` `check-backup-restore`: four boots over two images.
- Full regression (31 targets, now including check-backup-restore) passed
  on 2026-12-06 in 11m45s, and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: record files (2026-12-06)

- `kernel/kernel.c`: record-file code (`PF_*`, `pf_load`, `pf_save`,
  `pf_fill`, `pf_rrn`, `command_record_file(user, args, which)`,
  `script_retrieve_record`) sits before the RTVJOBA comment.
  `record_file_command()` (before `script_dispatch`) maps CRTPF/ADDRCD/
  CHGRCD/DLTRCD/DSPPFM/CLRPFM to `which` 0-5 for both the script
  dispatcher and the console loop. It works in `object_display_buffer`.
- `SCRIPT_ERROR` moved up next to `SCRIPT_COMMAND_FAILED` so earlier code
  can use it.
- RTVRCD is routed with RTVTIME, before step substitution (VAR must stay a
  name), so it calls `script_substitute()` on FILE and RRN itself; the
  first version forgot and printed its usage message.
- Capacity is (4096 - 20) / (1 + RCDLEN): 313 for RCDLEN(12).
- `Makefile` `check-record-file`: three boots (STUDENT builds and reads the
  file, including a script loop ending with MONMSG EXEC(LEAVE); GUEST adds
  via group *CHANGE; STUDENT clears it and a CRTOBJ-overwritten file is
  refused).
- Full regression (30 targets, now including check-record-file) passed on
  2026-12-06 in 11m16s, and every QEMU log shows "Timer interrupt OK".

### Earlier fix: selector format 2 guards downgrades (2026-12-06)

- Problem found after the group-change milestone: an older kernel treats a
  record with authority bit 2 as a torn tail, so it would append over the
  rest of the log. `kernel/object_store.c` now writes selector format 2
  (`SELECTOR_FORMAT`), accepts 1 or 2, and at mount rewrites valid format 1
  selectors as 2 (older slot first, same generation/bank/flags; damaged
  ones are left alone so fallback still works). Older kernels accept only
  format 1, so they now fail to mount instead of corrupting the log.
- `tests/object_store_compaction.c` `verify_selector_upgrade()` (return 21):
  new selectors are format 2, a format 1 selector is upgraded with data
  intact, and an unknown format 3 is refused.
- Full regression (29 targets) passed on 2026-12-06 in 10m40s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: object authority commands, group change (2026-12-06)

- `kernel/object_store.c`: `OBJECT_AUTH_GROUP_CHANGE` (4) and
  `OBJECT_AUTH_V4_MASK` in replay validation; `put_internal()` lets a
  non-owner replace an existing object when it has group change and the job
  group matches. New `object_store_set_group_change_as()` (setting it also
  sets group read) and kernel-only `object_store_get_authority()`.
  Downgrade hazard: an older kernel treats a record with bit 2 as a torn
  tail and would append over it; documented in object-storage-v1.md.
- `kernel/kernel.c`: `command_object_authority()` (GRTOBJAUT/RVKOBJAUT,
  owner or admin; acts as user 0 after the check) and
  `command_display_object_authority()` (DSPOBJAUT), placed before the
  WRKOBJ comment; dispatched in the console loop and in scripts. CRTOBJ and
  ADDLINE now accept a library the user does not own when the object
  already exists (the store then decides; new objects still need the
  library).
- Tests: `tests/object_store_compaction.c` adds group-change checks to
  `verify_object_authority()` (grant, replace, refuse delete/authority,
  persist across remount, other group refused, revoke).
  `Makefile` `check-object-authority`: five boots (STUDENT grants, GUEST
  replaces/extends, SECADM revokes/grants as admin and creates OTHER in
  group 20, OTHER refused, STUDENT revokes).
- Full regression (29 targets, now including check-object-authority)
  passed on 2026-12-06 in 10m44s, and every QEMU log shows "Timer interrupt
  OK".

### Earlier milestone: boot-time administrator recovery (2026-12-06)

- `kernel/kernel.c`: `parse_fdt_bootargs()` (after `parse_fdt_node_cell`)
  scans `/chosen/bootargs` for the whole word `open400.recover=secadm` and
  sets `boot_recover_admin`; called from `parse_fdt_timebase()`. QEMU
  `-append` does reach the FDT the kernel finds by scanning RAM (seen in
  the test). After `settings_load()` at boot, `profile_store_recover_admin()`
  runs, the console message is printed, and audit event 14 `RECOVERY`
  (detail 1 = re-created) is recorded.
- `kernel/profile_store.c` `profile_store_recover_admin()`: finds SECADM by
  name or re-creates it with `next_user_id`; sets flags to SECADM only,
  clears failures, pushes the current password into the history, zeroes
  salt and verifier, commits (rolls back on failure).
- Tests: model checks 25 (recover, reload, history refuses the old one) and
  26 (failed write rolled back). `Makefile` `check-admin-recovery`: five
  boots; SECADM deleted then re-created as 3001; a second recovery refuses
  the old password; a normal boot has no "Recovery:" line.
- Full regression (28 targets, now including check-admin-recovery) passed
  on 2026-12-06 in 9m58s, and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: password history, profile format 4 (2026-12-06)

- `include/open400i.h`: `OPEN400I_PASSWORD_REUSED` (-1003),
  `OPEN400I_PASSWORD_HISTORY` (3), and `history_salt` / `history_verifier`
  arrays in `struct open400i_user_profile`.
- `kernel/profile_store.c`: `O4PROF04`, 224-byte entries (history at offset
  80). `parse_v3_profiles(length, version)` reads v4, or v3 with empty
  histories; `profile_store_init()` returns 3 after a v3 upgrade, and the
  kernel prints "Profile table upgraded to format 4 (password history)".
  `password_in_history()` and `push_history()`. `set_password` refuses
  UNCHANGED, then REUSED, then pushes and stores; `reset_password` also
  pushes. Both now restore the snapshot if `store_password` refuses (it
  never changed anything before, but the push does).
- Cost: an owner change derives up to 5 verifiers (current, 3 history, new),
  about 4x the old cost under TCG; sign-on is unchanged.
- Tests: model check 22 now expects REUSED; new check 23 (history refused,
  persisted, oldest released) and 24 (v3 upgrade). `check-password-rules`
  boot 4 hits REUSED twice through CHGPWD. There is no QEMU test of a v3
  disk; the model covers it.
- Full regression (27 targets) passed on 2026-12-06 in 9m16s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: security audit log (2026-12-06)

- `kernel/kernel.c`: `AUDIT_EVENT_*` codes and the `audit_record()`
  prototype sit after the console prototypes near the top; `audit_load()`,
  `audit_record()` and `SYSTEM/AUDIT` follow `settings_save()`;
  `audit_write_event()` and `command_display_audit_log()` (DSPAUDLOG
  [n], admin only) sit before `command_display_system_status()`.
- Event names are one NUL-separated `char` array, not a `switch` returning
  literals: the first version used a switch, GCC turned it into a pointer
  table, and every name printed blank because pointer data is not
  relocated. Avoid both tables of pointers and switches of literals.
- Hooks: `boot_menu_select_profile()` (disabled profile, wrong password,
  lockout, first password, sign-on), `signon_replace_expired_password()`,
  `command_change_password()`, `command_create_profile()`,
  `command_change_profile()`, `command_delete_profile()` (copies the name
  before deleting), CHGTIMLMT and SIGNOFF in the command loop. A failed
  audit write prints "Could not write audit record." and the action goes on.
- Each event rewrites the whole object (up to 2580 bytes, 6 sectors), so
  every boot now adds a few log sectors.
- `Makefile` `check-audit-log`: four boots (SECADM admin actions; STUDENT
  refused DSPAUDLOG; CLERK wrong password then expired-password change;
  SECADM DLTUSRPRF, 50 CHGTIMLMT to wrap the ring, `DSPAUDLOG 3`). The
  damaged-log path (event 13) is covered by boot 5 since the backup tool.
- Full regression (27 targets, now including check-audit-log) passed on
  2026-12-06 in 9m06s, and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: 16 script variables, object count in the ABI (2026-12-06)

- `include/open400i_abi.h` now owns `OPEN400I_OBJECT_MAX_COUNT` (128) and
  `OPEN400I_OBJECT_LIST_MAX_BYTES`, so user programs can size a full
  listing; `include/open400i.h` no longer defines them.
- `apps/mi/object_reader.c` and `apps/mi/system_probe.c` use a `static`
  buffer of `OPEN400I_OBJECT_LIST_MAX_BYTES` (5120 bytes). It must not be
  on the stack: the user stack is one 4 KiB page. The loader zeroes .bss.
- `kernel/kernel.c` `SCRIPT_VAR_MAX` is 16 (was 8); the message reads
  "Too many variables (16 per job).", and HELP SCRIPT says "(16 max)".
  CALL SCRIPT's saved copies are sized by the same macro.
- `Makefile` `check-script-vars` job 5 (`DEMO/V16`, built with ADDLINE)
  declares 16 variables, prints `sum=18` from the first and last, and
  then fails on a 17th DCL with exit 4.
- Full regression (26 targets) passed on 2026-12-06 in 8m27s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: DSPSYSSTS, 128 objects (2026-12-06)

- `include/open400i.h`: `OPEN400I_OBJECT_MAX_COUNT` (128) and
  `OPEN400I_OBJECT_LIST_MAX_BYTES`. `kernel/object_store.c`
  `OBJECT_MAX_COUNT` uses it. Nothing on disk changes, because the index
  is rebuilt from the log; an older kernel would refuse past 32. Kernel
  listing buffers (`script_objects`, and the menu's `objects`, now static)
  and the user ABI cap (`USER_MAX_OBJECT_LIST_BYTES`) follow it. (The MI
  sample apps were moved to full-size buffers in the next milestone.)
- Compaction worst case: 128 * (1 header + 8 data + 1 commit) = 1280
  sectors, inside a 4096-sector bank.
- `object_store_usage()` gives the live objects, capacity, log sectors used
  and total, and the bank. `command_display_system_status()` handles
  `DSPSYSSTS`: up time from the timebase, the clock, memory, profiles,
  objects, log, and the time limit.
- `tests/object_store_compaction.c` fills to `OPEN400I_OBJECT_MAX_COUNT`
  (names DEMO/A00..). `Makefile` `check-clock` runs DSPSYSSTS at the start
  and again after job 8 (`DEMO/MANY`, a DOFOR that creates 40 objects); it
  expects 43-59 of 128, and WRKOBJ lists DEMO/N40.
- Full regression (26 targets) passed on 2026-12-06 in 8m21s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: RETURN (2026-12-06)

- `script_execute()` returns `SCRIPT_RETURN` (6) for `RETURN`. That
  includes `THEN(RETURN)`, which goes through the nested execute.
  `script_run_body()` prints "RETURN: script ends here." and leaves with
  exit status 0, so a called script's &P values are copied back.
- `Makefile` `check-script-call` job 11 `DEMO/RC` calls `DEMO/RT`, which
  sets &P1 and returns from inside an IF. The caller sees `rc=early`, then
  returns itself before its last step.
- Full regression (26 targets) passed on 2026-12-06 in 8m21s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: CALL SCRIPT PARM (2026-12-06)

- `script_execute()` sends `CALL SCRIPT` to `script_call_script()` before
  variable substitution, so `PARM(&name)` can see the variable itself.
  The name token is substituted separately. The `script_dispatch()` hook
  remains, but this path is used first.
- PARM parsing: `script_keyword_value()` returns the list; a wholly quoted
  list is one value. Items are `'quoted'`, `&var` (by reference: type and
  limit copied from the caller), or a substituted word. They are staged in
  `script_preset_*`, and `script_run_body()` declares them as `&P1`..`&P4`
  (variables 0..n-1) after resetting the table.
- After the body, &P values are copied out before the caller's table is
  restored. They are written back to by-reference sources only when the
  call succeeded (status 0, no cleanup failure).
- `Makefile` `check-script-call` job 10 `DEMO/PC`: *DEC 21 doubles to 42,
  `hi` becomes `hi!`, and a quoted `'a b'` arrives in `&P3` (written as
  `'\''a b'\''` inside the single-quoted choices). Five values are refused,
  and a called script that stops leaves `&S` unchanged.
- Full regression (26 targets) passed on 2026-12-06 in 8m17s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: CALL SCRIPT (2026-12-06)

- `kernel/kernel.c`: the step loop moved out of `script_job_run()` into
  `script_run_body()`. It returns the exit status and adds to the caller's
  commands and monitored counts. It resets the variables, blocks and IF
  state itself, and its step limit is per body.
- `script_call_script()`: `CALL SCRIPT lib/name` (checked in
  `script_dispatch()` before plain `CALL`). It saves `script_buffer`, the
  variable table, block stack, loop-continue flag and IF state in static
  copies, so only one level is possible: `script_call_depth` refuses
  deeper calls. It loads the called script with the job's authority, runs
  the body, prints "Called script X ended, status 0x.., N command(s) run.",
  and restores the caller. A nonzero status returns `SCRIPT_CALL_FAILED`,
  so MONMSG works; a failed program cleanup returns
  `SCRIPT_CLEANUP_FAILED`.
- `Makefile` `check-script-call` job 9 `DEMO/OUT`: `&A` survives a call
  whose script declares its own `&A`. It also covers a called script that
  stops (monitored), a refused second level (monitored, with `EXEC`), and
  a missing script (monitored).
- Stack: `-fstack-usage` puts `script_job_run` at 816 bytes and
  `script_execute` at 560. One more level fits easily in the 16 KiB boot
  stack.
- Full regression (26 targets) passed on 2026-12-06 in 8m13s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: DLYJOB (2026-12-06)

- `kernel/kernel.c` `script_delay()`: `DLYJOB DLY(n)`, with n from 1 to
  60, busy-waits n * `open400i_timebase_hz` ticks. The kernel's EE stays
  off, and the user time limit does not apply, because no user program
  runs. HELP SCRIPT lists it.
- `Makefile` `check-clock`: job 7 `DEMO/DL` prints before and after a 3 s
  delay, then `DLY(61)` stops it with status 4, and Elapsed must be
  3xxx ms.
- Full regression (26 targets) passed on 2026-12-06 in 8m13s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: saved system settings (2026-12-06)

- `kernel/kernel.c` `settings_load()` / `settings_save()`: the record
  `SYSTEM/SETTINGS` (see `docs/storage-formats.md`). It is loaded right
  after the profile store mounts. `CHGTIMLMT` saves it, and restores the
  old limit with a message if the save fails. DSPTIMLMT now prints
  `Program time limit: N s.` without "(until the next boot)", and HELP
  says the setting is kept across boots.
- `Makefile` `check-time-limit`: a third boot (STUDENT) must show
  `Program time limit: 5 s.`, the value SECADM set last, and no "damaged"
  message.
- New system-wide settings should be added to this record. Version its
  magic (`O4SET002`) and keep reading `O4SET001`.
- Full regression (26 targets) passed on 2026-12-06 in 8m06s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: per-job time limit (2026-12-06)

- Queue entry flags bits 16-27 (`JOB_FLAG_LIMIT_SHIFT`/`_MASK`) hold the
  job's TIMLMT. `job_queue_load()` accepts them, up to 3600.
- `submit_split_limit()` strips a trailing ` TIMLMT(n)` (any case) from
  SBMJOB arguments. It refuses 0, values over 3600 or malformed values, and
  a value over the system limit from anyone but an administrator. All
  three SBMJOB paths use it: interactive, script, and inside
  `command_submit_script()`. `command_submit_program()` takes the limit.
- `open400i_job_time_limit_seconds` (`kernel/user.c`, declared in
  `include/open400i.h`) overrides the system limit in
  `user_program_run()` when nonzero. `job_queue_select()` sets it for the
  selected job, and resets it after a script job. The menu loop resets it
  at the top of every pass, so a direct `CALL` never inherits it.
- WRKJOBQ shows ` TIMLMT(n)`; HELP mentions it.
- `Makefile` `check-time-limit`: the STUDENT boot adds TIMLMT(0), TIMLMT(9)
  (both refused), a 1 s program job (`timlmt(1)` in lower case) and a 1 s
  script job whose `CALL spin; MONMSG` carries on. The SECADM boot starts
  with `SBMJOB longrun TIMLMT(8)` under the 2 s system limit.
- Full regression (26 targets) passed on 2026-12-06 in 7m58s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: job finish times (2026-12-06)

- `kernel/kernel.c`: the new job log flag `JOB_LOG_FLAG_TIME` (16) means
  8 bytes (YYYYMMDD, HHMMSS as be32) follow the output.
  `job_log_save_record()` sets the flag when `clock_read()` works.
  `job_log_record_valid()` now does the check that both loaders shared, and
  allows for the extra 8 bytes; the buffers are `JOB_LOG_RECORD_MAX`.
- Job status index v2 `O4JIDX02`: 36-byte entries, with date and time
  after the name. `job_index_load()` accepts v1 and widens its entries in
  place (from the last one back), with time 0. `job_index_add()` takes the
  finish date and time and always writes v2. Under
  `-DOPEN400I_JOBIDX_WRITE_V1` it writes v1 instead; that build is for the
  upgrade test only.
- Display: `job_time_write()` prints " YYYY-MM-DD HH:MM:SS". WRKJOBH
  appends it to retained and earlier lines. DSPJOB, for a log or the
  index fallback, adds a `Finished: ... UTC` line, or `Ended:` for ENDJOB.
  Lines whose time is unknown look exactly as before.
- `Makefile`: `check-clock` now also runs a submitted, ended and called
  job and checks the WRKJOBH and DSPJOB output. The new
  `check-jobidx-upgrade` links `build/jobidx-v1/open400i.elf` (only
  `kernel.c` is recompiled with the define), runs 5 jobs with it, and boots
  the current kernel. Job 1 must be listed without a time, then a 6th job
  rewrites the index as v2, and jobs 1 and 2 are then listed from it.
- The time is when the log was saved (the end of the job), not its start.
- Full regression (26 targets, now with `check-jobidx-upgrade`) passed on
  2026-12-06 in 7m46s, and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: wall clock from RTAS (2026-12-06)

- Review pass first: `install_timeout_vector()` now finds the trampoline's
  length from the two symbols' addresses. Subtracting the pointers directly
  is undefined behaviour, and `-fanalyzer` flagged it. A `-fanalyzer` and
  cppcheck pass over the kernel found nothing else. cppcheck cannot parse
  the `register ... __asm__` files.
- `kernel/kernel.c`: `parse_fdt_cpu_cell()` is now a wrapper around
  `parse_fdt_node_cell()`, which can also read the root-level `/rtas`
  node. `parse_fdt_timebase()` stores the `get-time-of-day` token in
  `clock_rtas_token`.
- `clock_read()` makes the KVMPPC_H_RTAS hypercall (r3 = 0xF000, r4 = a
  static args buffer: token, nargs 0, nret 8). QEMU answers with the host's
  UTC time. It range-checks the result, and returns 0 if the token is
  missing or the status is nonzero. `clock_format()` writes YYYY-MM-DD and
  HH:MM:SS; `clock_write_now()` prints them, or "not available".
- Boot prints `Clock: ... UTC` after the Timebase line. Console `DSPTIME`
  prints `Date and time: ... UTC`. The script step `RTVTIME DATE(&d)
  TIME(&t)` goes through `script_store_keyword()` like RTVJOBA. HELP,
  HELP SCRIPT and the command list are updated.
- `Makefile` `check-clock`: the boot line, DSPTIME (checked against the
  host's UTC year), RTVTIME, a `:` at position 3 of the time, and a too-short
  variable (job status 4).
- Full regression (25 targets, now with `check-clock`) passed on
  2026-12-06 in 7m33s, and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: configurable time limit, resumable timer (2026-12-05)

- `kernel/syscall.S`: `open400i_timeout_trampoline` (9 words) is copied
  to 0x900 and 0x400900 by `install_timeout_vector()` in `kernel/user.c`,
  which patches the handler address into words 5 and 6 (lis/ori). The
  trampoline saves user r12 in SPRG1, and r11 and CTR in frame gpr[30] and
  gpr[31]. The other vectors' shared trampoline clobbers r12 and CTR, so
  only fault paths that never resume may use it.
- `open400i_timeout_vector_handler`: saves CR in frame gpr[29]. While
  `timeout_chunks` (frame offset 296, `_Static_assert`ed) is nonzero, it
  counts one off, sets DEC to 0x7FFFFFFF, restores CR, CTR, r11 and r12,
  and `rfid`s back to the program. Otherwise it takes vector 9 as before.
- `user_program_run`: limit ticks = hz * `open400i_user_time_limit_seconds`;
  chunks = (ticks-1)/0x7FFFFFFF, and the first DEC value is the remainder.
  The stop message prints the limit in force.
- `include/open400i.h`: `OPEN400I_TIME_LIMIT_DEFAULT` (2) and `_MAX`
  (3600). `kernel/kernel.c`: `DSPTIMLMT` for anyone, and `CHGTIMLMT n` via
  `command_require_admin`; both appear in the command list and HELP. They
  are console commands only, not script steps.
- `apps/mi/longrun.c`: waits 3 s of timebase (it assumes 512 MHz) with
  known r11, r12, CTR and cr7, then exits with a mask of what changed.
- `Makefile` `check-time-limit`, second boot as SECADM: three refused
  `CHGTIMLMT` values, then a 10 s limit, `CALL longrun` (registers
  preserved, about 3000 ms), and 5 s with `CALL spin` (stopped at about
  5000 ms). The STUDENT boot checks `DSPTIMLMT` and the refused change.
  Both runs need a resume to pass: the first DEC is 1.6 s and 0.8 s.
- The resume path is the start of real preemption. A time slice would
  also need every GPR, LR, XER and FP state saved, and a second context.
- Full regression (24 targets) passed on 2026-12-05 in 7m21s, and every
  QEMU log shows "Timer interrupt OK".

### Earlier milestone: user-program time limit (2026-12-05)

- `kernel/syscall.S`: `open400i_timeout_vector_handler` sets vector 9 and
  joins the common fault path. `open400i_user_enter` now enters user mode
  with MSR 0xC030 (EE set); the kernel keeps EE clear, because every
  interrupt clears it and the resume path restores the supervisor MSR.
- `kernel/user.c`: vectors 0x900 and 0x400900 are installed with the
  others. `user_program_run` writes DEC = timebase_hz * 2 (capped at
  0x7FFFFFFF) before entering the program. That also discards a pending
  decrementer. On vector 9 it prints "Program stopped: time limit (2 s)
  exceeded." and returns 0x900 instead of the fault report.
  `USER_TIME_LIMIT_SECONDS` and that message must stay in step.
- `apps/mi/spin.c` (`build/mi-spin.elf`): prints one line, then spins.
- `Makefile`: `check-time-limit` runs `CALL spin`, `CALL sample`, then
  `SBMJOB spin` and `RUNJOB`, and checks both stops, the 0x900 codes, the
  sample's output, the job-failure message and an Elapsed of about 2000 ms.
- The limit is not a time slice: nothing resumes the program, and the
  kernel stays single-threaded.
- Full regression (24 targets, including `check-time-limit`) passed on
  2026-12-05 in 7m12s, and every QEMU log shows "Timer interrupt OK".

### Earlier milestone: SBMJOB from scripts (2026-12-05)

- `kernel/kernel.c` `script_dispatch()`: `SBMJOB SCRIPT lib/name` calls
  `command_submit_script()` (which now sets `command_completed` on
  success) and `SBMJOB program` looks the name up in the catalog and calls
  `command_submit_program()`; both report `SCRIPT_COMMAND_FAILED` so
  `MONMSG` works. Prototypes for both sit above `script_dispatch()`. The
  running job stays in the queue until its log is saved, as before;
  `job_queue_enqueue()` reloads and rewrites the queue, so the running
  entry is kept. HELP SCRIPT lists SBMJOB.
- `Makefile`: `check-script-call` job 6 (`DEMO/CH`) submits `DEMO/CH2`
  (job 7) and `sample` (job 8), and a monitored unknown program; the next
  two `RUNJOB`s run jobs 7 and 8.
- Full regression (exit 0, about 7 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: condition expressions (2026-12-05)

- `kernel/kernel.c`: `script_condition()` is now a recursive-descent parser
  (`script_condition_or/and/primary()`, `script_at_word()`): `*OR` of
  `*AND`s of primaries, where a primary is `( ... )`, `*NOT primary`, or a
  `script_comparison()` term. Nesting is capped at 8 levels.
  `script_operand()` stops unquoted words at `)`; a lone `1`/`0` term also
  ends before `)`. `*NOT` moved out of `script_comparison()`. The four
  "Malformed COND" messages and HELP SCRIPT describe the new syntax.
- `Makefile`: `check-script-numbers` job 2 (`DEMO/O`) no longer expects the
  mixed `*AND`/`*OR` refusal; it checks `paren-ok`, `prec-ok` (`a = a *OR
  b = c *AND 1 = 2` is true only with `*AND` first) and that `COND(*NOT)`
  is malformed (status 4).
- Full regression (exit 0, about 7 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: *LGL variables (2026-12-05)

- `kernel/kernel.c`: `script_var_decimal[]` now means 0 `*CHAR`, 1
  `*DEC`, 2 `*LGL`; DCL accepts `TYPE(*LGL)` (LEN 1 only, default `'0'`).
  A `*LGL` value that is not `0`/`1` is evaluated with `script_condition()`
  (forward-declared above `script_variable_step()`). `script_comparison()`
  accepts `*NOT term` and a lone `1`/`0` term when the condition ends or
  `*AND`/`*OR` follows. DOFOR now insists on type 1 (`*DEC`) exactly.
- `Makefile`: `check-script-numbers` job 13 (`DEMO/LG`): `*NOT &F` on the
  default, `CHGVAR ... VALUE(&A *EQ abc)`, `&F *AND %LEN(&A) *EQ 3`,
  `flag=1`, then `VALUE(maybe)` (status 4).
- Full regression (exit 0, about 6.9 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: job elapsed time (2026-12-05)

- `kernel/kernel.c`: `parse_fdt_pft_shift()` is now a thin caller of
  `parse_fdt_cpu_cell()`, which also serves `parse_fdt_timebase()` (CPU
  node `timebase-frequency`, kept in `open400i_timebase_hz`, default
  512 MHz; checked by booting with a different default, the FDT value
  won). `console_write_elapsed()` prints `Elapsed: N ms`. Script jobs print
  it after `N command(s) run.` while the console is still captured, so the
  saved job log and `DSPJOB` include it; program jobs print it right after
  `user_program_run()` (console only; program logs are unchanged). Boot
  prints `Timebase: N Hz` after `RAM map found`.
- No record format changed, so `docs/storage-formats.md` is untouched;
  start/end clock times still need a real-time clock source.
- `Makefile`: `check-boot` requires the Timebase line; `check-script-call`
  expects at least six Elapsed lines (four script jobs, one program, and
  the `DSPJOB 1` replay); `check-script-blocks` expects one.
- Full regression (exit 0, about 6.8 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: timer interrupt fixed (2026-12-05)

- Root cause, found with `qemu-system-ppc64 ... -d int -D qint.log`: QEMU
  raised DECR about every 20 ms as intended (12 times during the wait loop),
  but `open400i_timer_vector_handler` incremented with `addi 0, 0, 1`. On
  PowerPC `addi rD, 0, n` means `li rD, n` (RA=0 is the literal zero), so
  every tick stored 1 and the loop never saw 3. Earlier theories in the
  RUNJOB *ALL section (SF mode, AIL, TCG delivery) were wrong.
- `boot/entry.S`: increment with `nor 0,0,0; neg 0,0`; choose the next DEC
  interval with `subf`/`sradi`/`andc` instead of `cmpdi; bge`, because the
  handler saves only r0 and r3 and must not change CR (the interrupted
  code may sit between a compare and its branch) or XER.
- `Makefile`: `check-boot` again requires `Timer interrupt OK`. README's
  expected-output block and the wait-loop comment in `kernel/kernel.c`
  updated. Same pitfall applies to any future handler written with r0.
- Full regression (exit 0, about 6.8 minutes): the same 23 targets with the
  strict timer check, plus `git diff --check`; all 39 QEMU boot logs in
  `build/` show `Timer interrupt OK`.

### Earlier milestone: *DEC multiply and divide (2026-12-05)

- `kernel/kernel.c` `script_decimal_expression()`: `*` and `/` join `+` and
  `-`; the arithmetic is done in 64 bits and anything of 10+ digits comes
  back as 1,000,000,000 so the LEN check reports it. It now returns -1
  after printing `Division by zero.`; the CHGVAR/DCL caller prints the
  usage line only for a malformed value.
- `Makefile`: `check-script-numbers` jobs 11-12 (`DEMO/MD`: `m-42`, `d-8`,
  then `99999 * 99999` overflow; `DEMO/DZ`: `4 / 0`), run with `RUNJOB *ALL`
  before the closing `DSPMSG`.
- Full regression (exit 0, about 7.3 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: completion notices in a full queue (2026-12-05)

- `kernel/kernel.c` `msgq_send()`: when the queue is full and nothing is
  read, a send from sender 0 (`*SYSTEM`) now drops the oldest unread
  `*SYSTEM` entry. Sends from profiles are still refused with -28, so
  completion notices never push out a person's message. Record format
  unchanged (`docs/storage-formats.md` updated).
- `Makefile`: `check-script-blocks` and `check-script-numbers` (10 jobs
  each) assert that `Completion message not saved` no longer appears;
  `check-script-numbers` ends with `DSPMSG` and checks that job 10's notice
  is there and job 1's was replaced.
- Full regression (exit 0, about 7.5 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: RTVJOBA (2026-12-05)

- `kernel/kernel.c`: `script_job_user_id` / `script_job_number` are set at
  the start of `script_job_run()`; `script_store_keyword()` puts text into
  the variable named by `KEYWORD(&n)` (length checked against LEN), and
  `script_retrieve_job()` handles `RTVJOBA USER(&u) NBR(&n)` (at least one
  keyword; errors are status 4). HELP SCRIPT line added.
- `Makefile`: `check-script-numbers` job 10 (`DEMO/RJ`): `who=STUDENT job=10`,
  then `RTVJOBA USER(&X)` with `&X` undeclared.
- Full regression (exit 0, about 7.2 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: %SCAN (2026-12-05)

- `kernel/kernel.c`: `script_is_scan()`, `script_function_variable_at()` and
  `script_parse_scan()`; `script_substitute()` replaces
  `%SCAN('text' &n)` / `%SCAN(&p &n)` with the 1-based position or 0.
  An empty pattern, a missing source, or anything else is
  `Usage: %SCAN('text' &name) or %SCAN(&pattern &name)` (status 4).
  `script_is_function()` covers it for `*CAT`.
- `Makefile`: `check-script-numbers` job 9 (`DEMO/SC`): `%SCAN` in a `*DEC`
  `DCL` value (`p3`), in an `IF` (`nozz`), then a malformed call.
- Full regression (exit 0, about 7.0 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: %LEN and %TRIM (2026-12-05)

- `kernel/kernel.c`: `script_is_len_or_trim()`,
  `script_parse_function_variable()` and `script_is_function()` (used by
  `script_concatenate()` to keep any `%...(...)` call as one operand).
  `script_substitute()` expands `%LEN(&n)` to the value's length in digits
  and `%TRIM(&n)` to the value without outer blanks. Variables are not
  blank-padded, so `%LEN` is the current length, not the declared `LEN`.
- `Makefile`: `check-script-numbers` job 8 (`DEMO/LT`): `<ab c>`, `len8`,
  `%TRIM` inside `*CAT`, `%LEN` in an `IF`, then a malformed `%LEN(S)`.
- Full regression (exit 0, about 7.0 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: MONMSG EXEC and object command failures (2026-12-05)

- `kernel/kernel.c`: `command_completed` is set only on the success path of
  CRTLIB, CRTOBJ, ADDLINE, DSPOBJ, DLTOBJ, DLTLIB, CHGOBJOWN, WRKOBJ and
  WRKLIB (the console ignores it). `script_dispatch()` clears it and returns
  `SCRIPT_COMMAND_FAILED` (-6) when it stays 0. Right after
  `script_execute()`, the step loop now handles both CALL and command
  failures: a following `MONMSG` or `MONMSG EXEC(step)` is consumed, counted
  as monitored, and its step goes into `pending` (printed as `  exec: `);
  without one, a command failure is ignored as before and a CALL failure
  still stops the job (status 3). The old CALL-only MONMSG block further
  down is gone. A `MONMSG` with anything but `EXEC(...)` is a script error.
- `Makefile`: `check-script-call` job 5 (`DEMO/EX`): monitored CRTLIB with
  EXEC, an unmonitored DLTOBJ failure, a monitored CALL whose EXEC is a
  GOTO, and a malformed MONMSG (status 4). The CALL-monitored count is 3.
- Full regression (exit 0, about 7.0 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: DOUNTIL and DOFOR (2026-12-05)

- `kernel/kernel.c`: `script_loop_continue` is set by `ENDDO` and `ITERATE`
  just before they jump back to a loop's own step and cleared after that
  step runs. `DOWHILE` ignores it; `DOUNTIL` enters without testing on a
  first pass and tests on a continuing one; `DOFOR` sets `&n` to `FROM` on
  a first pass and adds `BY` on a continuing one, then compares with `TO`
  (direction from the sign of `BY`; `BY(0)` refused; the LEN digit bound
  applies). Both are block openers for skipping.
- `Makefile`: `check-script-blocks` jobs 9-10 (`DEMO/U`: two passes, then a
  DOUNTIL whose condition already holds runs once; `DEMO/F`: FROM(10) TO(4)
  BY(-3) with ITERATE at 7, ends with &J = 1, then a loop that never runs).
- Seen in that log, not new: with ten jobs the submitter's message queue
  fills, so later jobs print `Completion message not saved (message queue
  full or invalid).`; the job still succeeds.
- Full regression (exit 0, about 6.9 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: SELECT/WHEN/OTHERWISE (2026-12-05)

- `kernel/kernel.c`: `script_select_step()`, called from the step loop for
  `SELECT`, `WHEN`, `OTHERWISE` and `ENDSELECT`. `SELECT` pushes a
  `SCRIPT_BLOCK_SELECT` entry whose `script_block_start` slot is reused as a
  "a WHEN was taken" flag. A `WHEN` evaluates its condition only while
  nothing matched; a taken single step is returned to the loop and run with
  `nested` set (like an IF's THEN, so `THEN(LEAVE)` works); a taken `DO`
  pushes a branch entry, a skipped one is passed over. `ENDDO` refuses to
  close a SELECT. `script_opens_block()` counts SELECT and WHEN/OTHERWISE
  DO openers, and `script_skip_blocks()` closes on ENDDO or ENDSELECT; its
  error is now `DO or SELECT without a matching ENDDO or ENDSELECT.`.
- `Makefile`: `check-script-blocks` jobs 7-8 (`DEMO/S`: a SELECT inside a
  DOWHILE with a single-step WHEN, a DO WHEN that must run once, an
  OTHERWISE, and `WHEN ... THEN(LEAVE)`; `DEMO/T`: WHEN outside SELECT).
- Docs: README, script-language.md, plan, HELP SCRIPT.
- Full regression (exit 0, about 6.9 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: DOWHILE, LEAVE, ITERATE (2026-12-05)

- `kernel/kernel.c`: scripts now keep a block stack
  (`script_block_kind/start/depth`, 8 entries). A taken `IF THEN(DO)` or
  `ELSE CMD(DO)` pushes a branch entry (`script_else()` returns 2 for an
  entered ELSE block); `DOWHILE` (`script_execute()` returns
  `SCRIPT_LOOP_ENTER`/`SKIP`) pushes a loop entry holding the offset of its
  own step. `ENDDO` pops: a loop jumps back to the `DOWHILE` step, which
  re-tests; a branch (or an empty stack, as before) skips a following ELSE.
  `LEAVE` pops to the innermost loop and calls `script_skip_blocks()` with
  the number of blocks it closes; `ITERATE` pops it and jumps to its test.
  `GOTO` empties the stack. `script_opens_block()` counts `DOWHILE` so
  skipped blocks nest correctly. The step limit still stops endless loops.
- `Makefile`: `check-script-blocks` jobs 5-6 (`DEMO/W`: ITERATE skips `it2`,
  LEAVE at 4, a never-entered loop; `DEMO/X`: LEAVE from inside an
  `IF THEN(DO)` block, then `LEAVE outside a DOWHILE loop.`, status 4). The
  job queue holds 4 entries, so they are submitted after the first four run,
  with `RUNJOB *ALL`.
- Docs: README, script-language.md (table, differences), plan, HELP SCRIPT.
- Full regression (exit 0, about 6.8 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: %SST in scripts (2026-12-05)

- `kernel/kernel.c`: `script_is_substring()` and `script_parse_substring()`;
  `script_substitute()` expands `%SST(&name start length)` (any case, 1-based,
  up to 3 digits each) before `&name` substitution, so it works in any step,
  `IF` condition or value. `script_concatenate()` keeps `%SST(...)` as one
  operand even though it contains blanks. Errors: `Usage: %SST(&name start
  length)`, `%SST is outside the variable's value.` or an undeclared
  variable, all exit status 4. One line added to `HELP SCRIPT`.
- `Makefile`: `check-script-numbers` job 7 (`DEMO/SST`): `<OPEN>`, `400x`
  via `*CAT`, `first4` from an `IF`, then the out-of-range error.
- Docs: script-language.md table row and differences entry, README, plan.
- Full regression (exit 0, about 7.2 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: RUNJOB *ALL, BSS fix, timer issue (2026-12-05)

- `kernel/kernel.c`: `RUNJOB *ALL` sets `run_all_remaining` to the ready
  count (`job_queue_ready_count()`); the top of `boot_menu_select_program()`
  starts the next job while it is non-zero (a program returns to the caller
  and re-enters), then prints `RUNJOB *ALL finished: N job(s) started.`.
  The bound stops a job that stays queued from being retried forever.
- **Bug fix, `boot/entry.S`:** the BSS clear loop stored `r0`, which was
  never set, so every BSS doubleword started as the firmware's `r0` (0x3000,
  apparently the MSR). Globals at offset 4 of a doubleword were non-zero at
  boot. Found because `run_all_started` printed 12288. `li 0, 0` added.
- **Known issue exposed by the fix:** `open400i_timer_ticks` used to start at
  0x3000, so the decrementer smoke test passed without waiting. With a zero
  counter, only one decrementer interrupt arrives (and apparently only after
  the wait loop ends, when console hcalls run), even with a 100,000-tick
  interval or `sync; isync` in the loop. MSR reads 0x3000 after the test (SF
  clear, so the kernel runs in 32-bit mode). Not solved. The boot now waits
  at most about 0.5 s and prints `Timer interrupt not observed (n of 3
  ticks)`; `check-boot` accepts either line. Nothing else uses the timer yet.
- Timer debugging notes (time-boxed, not solved): inside the wait loop MSR
  is 0xB000 (EE set); after the loop SRR1 is 0xB000 and SRR0 points into the
  loop, so the one interrupt is taken from the loop with EE on. DEC read
  right after the loop shows it was reloaded only ~7-8M ticks (~15 ms)
  earlier, with both a 0.5 s and a 2 s wait: the first interrupt seems to
  arrive just before the loop ends instead of 20 ms after it starts.
  Replacing the loop hint with `mfmsr/mtmsrd` or `sync; isync` changed
  nothing, and so did booting with `-accel tcg,thread=single` or
  `-icount shift=auto`, or with `-cpu power9` (all still "1 of 3 ticks"). Next ideas: check
  whether SLOF leaves LPCR or HDEC state that affects DEC, try the handler
  with the kernel switched to 64-bit mode (MSR[SF]=1).
- `Makefile`: `check-job-control` boot 3 (two ready jobs and a held one,
  `RUNJOB *ALL` twice); `check-boot` timer grep as above.
- Full regression (exit 0, about 7.2 minutes, the timer wait adds ~0.5 s per
  boot): the same 23 targets, plus `git diff --check`. Every test still
  passes with BSS really zeroed.

### Earlier milestone: *CAT/*BCAT/*TCAT (2026-12-05)

- `kernel/kernel.c`: `script_concatenate()` (with `script_cat_operator()`)
  joins a `*CHAR` value when an operator appears outside quotes; quoted
  operands are literal, words are substituted one at a time. A wholly quoted
  `VALUE('a *CAT b')` is plain text: `script_keyword_value()` now records
  that in `script_value_was_quoted`, which `script_variable_step()` copies
  right after reading VALUE (later TYPE/LEN lookups reset it).
- `Makefile`: `check-script-numbers` job 6 (`DEMO/CAT`, built with CRTOBJ
  plus ADDLINE) checks all three operators, a quoted literal, and the
  missing-operand error.
- Full regression (exit 0, about 6.6 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: ADDLINE for multi-line objects (2026-12-05)

- `kernel/kernel.c`: `command_add_line()` reads the object with the user's
  authority into `object_display_buffer` (a missing object counts as empty),
  adds a newline if needed, the text and a newline, and writes it back with
  `object_store_put_as()` (so only the owner succeeds). Limit 4096 bytes
  (scripts still run only up to 1024). Wired into the console, the script
  allow-list, `HELP`, `HELP SCRIPT`, and the command list line.
- `Makefile`: `check-script-numbers` builds `DEMO/ML` with two ADDLINEs and
  runs it as job 5.
- Full regression (exit 0, about 6.5 minutes): the same 23 targets, plus
  `git diff --check`.

### Earlier milestone: script language reference (2026-12-05)

- `docs/script-language.md`: steps, allowed commands, statements, exit
  statuses, an example, and a "Differences from IBM i CL" section (not
  checked against a real IBM i). README links it from the scripts section.
- `Makefile`: `check-script-numbers` also runs the document's example as job
  4 (expects DEMO/ITEM1-3 and `three`). Keep the two in step.
- Full regression (exit 0, about 6.5 minutes): the same 23 targets as the
  previous milestone, plus `git diff --check`.

### Earlier milestone: script numbers and compound conditions (2026-12-05)

- `kernel/kernel.c`: per-variable `script_var_limits` and
  `script_var_decimal`; `script_parse_integer()` (optional sign, 1-9 digits),
  `script_format_integer()`, `script_decimal_expression()` (a, a + b, a - b).
  `script_variable_step()` now validates TYPE(*CHAR|*DEC), applies LEN on
  CHGVAR as well as DCL (a *CHAR CHGVAR longer than its LEN is refused, which
  was not checked before), and stores *DEC results normalised. Conditions are
  `script_comparison()` (six operators, numeric when both sides parse as
  integers) chained by `script_condition()` with all-*AND or all-*OR.
  `HELP SCRIPT` lists the new forms.
- `Makefile`: `make check-script-numbers` (one boot, three script jobs).
- Full regression (exit 0, about 6.5 minutes): the earlier 22 targets plus
  `check-script-numbers`, and `git diff --check`.

### Earlier milestone: WRKJOBH lists earlier jobs (2026-12-05)

- `kernel/kernel.c`: `job_log_history()` remembers the retained log IDs and
  then prints index entries without a log under "Earlier jobs (status only,
  newest first):" (name plus `status=0x...` or `ENDED`).
- `Makefile`: `check-sequential-jobs` expects job 1 in that section.
- Full regression (exit 0, about 6.3 minutes): the same 22 targets as the
  script-blocks milestone, plus `git diff --check`.

### Earlier milestone: script blocks (2026-12-05)

- `kernel/kernel.c`: `script_execute()` reports IF outcomes through
  `script_if_state` (`SCRIPT_IF_TRUE`, `_FALSE`, `_TRUE_DO`, `_FALSE_DO`).
  The step loop then skips a false block with `script_skip_block()` (counts
  nested openers via `script_opens_block()`) and handles a following ELSE
  with `script_else()`; a taken `ELSE CMD(step)` is run on the next loop
  pass from a `pending` buffer (echoed as `  else: ...`), so GOTO, CALL and
  MONMSG behave as in any step. A normal-flow `ENDDO` skips a following
  ELSE. There is no block stack: a GOTO out of or into a block is allowed
  and simply continues there. `HELP SCRIPT` lists the block syntax.
- `Makefile`: `make check-script-blocks` (one boot, four script jobs). Its
  output checks use `grep -aE "^text.?$$"` because console lines end in CR LF.
- Full regression (exit 0, about 6.3 minutes): the earlier 21 targets plus
  `check-script-blocks`, and `git diff --check`.

### Earlier milestone: job status index (2026-12-05)

- `kernel/kernel.c`: `job_index_load()`, `job_index_add()` and
  `job_index_report()` maintain `SYSTEM/JOBIDX<user-id>` (`O4JIDX01`, 32
  entries of job ID, exit status, job log flags, name; FNV; owned by the
  profile so `DLTUSRPRF` discards it). `job_log_save_record()` calls
  `job_index_add()` after a successful log write, so program runs, script
  jobs and `ENDJOB` entries are all indexed. `job_log_display()` falls back
  to `job_index_report()` for `DSPJOB id` when no retained log matches.
- `Makefile`: `check-sequential-jobs` now expects `DSPJOB 1` (pushed out of
  the four-log ring) to report job 1 from the index, and `DSPJOB 9` to
  report "Saved job log not found."
- Full regression (exit 0, about 6 minutes): the same 21 targets as the
  script-control milestone (which also covers `HELP SCRIPT`), plus
  `git diff --check`.

### Earlier milestone: script control flow (2026-12-05)

- `kernel/kernel.c`: the step loop in `script_job_run()` now strips a label
  with `script_split_label()` and runs the rest through `script_execute()`,
  which handles `MONMSG` (no-op), `DCL`/`CHGVAR`, `GOTO` (returns
  `SCRIPT_GOTO`; the loop rescans from the start with `script_find_label()`),
  `IF COND(...) THEN(...)` (`script_condition()`, one level, THEN may be any
  step including `GOTO` or `CALL`), and otherwise substitution and
  `script_dispatch()`. `SCRIPT_ERROR` covers variable, label and IF errors
  (exit status 4); more than `SCRIPT_STEP_LIMIT` (256) steps gives exit 5.
  `script_keyword_value()` now keeps nested parentheses and inner quotes for
  values like `COND('a b' *EQ x)` and `THEN(GOTO CMDLBL(X))`.
- `boot_menu_select_program()`: the command buffer is 192 bytes, and
  `tools/qemu_console_check.py` accepts responses up to 191 characters.
- `HELP SCRIPT` prints a summary of the script language (checked by
  `check-script-control`).
- `Makefile`: `make check-script-control` (one boot, four script jobs).
- Full regression (exit 0, about 6.1 minutes): the earlier 20 targets plus
  `check-script-control`, and `git diff --check`.

### Earlier milestone: script variables (2026-12-05)

- `kernel/kernel.c`: before `script_job_run()`: `script_keyword_value()`
  (KEYWORD(...) with optional '...' quoting), `script_substitute()` (&name
  to value, 95-character limit), `script_var_argument()`, and
  `script_variable_step()` for `DCL` and `CHGVAR`. State is a per-job table
  (8 names of 10 characters, 32-character values) reset at job start. In the
  step loop, DCL/CHGVAR are handled first; any other step is substituted,
  echoed as `  = <expanded>` when it changed, then dispatched. Variable
  errors print the reason and `Variable error; job stopped.`, exit status 4.
- `Makefile`: `make check-script-vars` (one boot, four script jobs). Its
  choices string uses double quotes because the scripts contain `'`.
- Full regression (exit 0, about 5.8 minutes): the earlier 19 targets plus
  `check-script-vars`, and `git diff --check`.

### Earlier milestone: ended jobs in history (2026-12-05)

- `kernel/kernel.c`: job log flag defines moved up next to the other job log
  constants, plus `JOB_LOG_FLAG_ENDED` (8) and a forward declaration of
  `job_log_save_record()`. `ENDJOB` saves an `ENDED` record (job name,
  script flag, output "Ended by ENDJOB before it ran.") before removing the
  queue entry; a stop in between leaves the job queued, so `ENDJOB` can be
  repeated. `DSPJOB` prints `Status: ENDED (did not run)` instead of an exit
  status and `WRKJOBH` prints `ENDED`. Older kernels ignore the new flag bit
  and would show exit status 0 for such entries.
- `Makefile`: `check-job-control` boot 2 now expects the ENDED entry for job 3
  from `DSPJOB 3` and `WRKJOBH`.
- Full regression (exit 0, about 5.6 minutes): the same 19 targets as the
  monitored-CALL milestone, plus `git diff --check`.

### Earlier milestone: monitored CALL steps (2026-12-05)

- `kernel/kernel.c`: step splitting moved into `script_next_step()`. When a
  `CALL` step returns `SCRIPT_CALL_FAILED`, `script_job_run()` peeks at the
  next step; if it is `MONMSG` (any case, no arguments) both are consumed,
  `CALL failure monitored; job continues.` is logged and the job goes on with
  exit status 0 and a final `N monitored failure(s).` line. Otherwise it logs
  `Job stopped (no MONMSG after the CALL).` and exits with status 3 as
  before. `script_call()` messages lost their "; job stopped" suffix. A
  cleanup failure (`SCRIPT_CLEANUP_FAILED`) is never monitored.
- `Makefile`: `check-script-call` adds `DEMO/MON` (two monitored failures,
  a stray `MONMSG`, then a final step); later job IDs shift by one.
- Full regression (exit 0, about 5.6 minutes), covering this and the
  job-completion milestone, plus `git diff --check`:

```bash
make check-boot check-command-shell check-job-queue check-job-log \
  check-password-change check-sequential-jobs check-object-storage \
  check-object-store-model check-profile-store-model check-profile-admin \
  check-object-lifecycle check-system-namespace check-job-control \
  check-command-script check-script-call check-format-migration \
  check-message-queue check-password-rules check-user-abi
```

### Earlier milestone: job completion messages (2026-12-05)

- `kernel/kernel.c`: `job_notify_completion()` (with small `text_append*`
  helpers) sends `Job <id> (<name>) completed, exit status 0x<hex>.` or
  `... failed, code 0x<hex>.` from sender ID 0, shown as `*SYSTEM`, to the
  submitter's message queue. It runs only for queued jobs and only after the
  log is saved and the job is dequeued, in both the program path of `RUNJOB`
  and `script_job_run()`. `msgq_send()` names sender 0 `*SYSTEM`.
- `Makefile`: `check-job-queue` (DSPMSG after RUNJOB) and
  `check-message-queue` (script job) look for the notice.

### Earlier milestone: password rules (2026-12-05)

- `kernel/profile_store.c`: `store_password()` refuses a password equal to the
  profile name ignoring case (`OPEN400I_PASSWORD_MATCHES_NAME`, -1001), so
  set, reset and create all share it; `profile_store_set_password()` refuses
  the current password (`OPEN400I_PASSWORD_UNCHANGED`, -1002) before taking a
  snapshot. `profile_store_create()` now returns the store_password error
  instead of a generic -22. Refusals change nothing (model test check 22).
- `kernel/kernel.c`: `console_report_password_rule()` prints the reason at
  first sign-on, expired-password replacement (which previously did its own
  "must differ" check), `CHGPWD`, `CRTUSRPRF` ("Profile not created.") and
  `CHGUSRPRF RESETPWD` ("Password not reset.").
- `Makefile`: `make check-password-rules` (three boots).
- Full regression (exit 0, about 5.6 minutes): all earlier targets plus
  `check-password-rules`.
- `docs/storage-formats.md`: new reference for every kernel record format
  (profile table, job queue, job log ring, message queue, library marker)
  and the one-way upgrade rules. No format changed in this milestone.

### Earlier milestone: message queues (2026-12-05)

- `kernel/kernel.c`: `SYSTEM/MSGQ<user-id>` records (`O4MSGQ01`, up to 8
  entries of flags, sender ID, sender name, 80-byte text, FNV checksum),
  written with `object_store_put_owned` so they belong to the recipient and
  `DLTUSRPRF` discards them. `msgq_send` drops the oldest read message when
  full and refuses when all 8 are unread. Commands: `SNDMSG TOUSR(...)`
  (console and scripts; plain `SNDMSG text` still prints into a script's log),
  `DSPMSG` (marks read), `CLRMSGQ`. `kernel_main` prints the unread count after
  sign-on. Senders whose profile was deleted show as `*RETIRED:<id>`.
- `Makefile`: `make check-message-queue` (two boots).
- Full regression (exit 0, about 5.2 minutes): all earlier targets plus
  `check-message-queue`.

### Earlier milestone: sign-on by name, automated upgrade test (2026-12-05)

- `kernel/kernel.c`: the `Profile: ` prompt now reads a visible line; a single
  digit selects from the list as before, anything else is looked up with
  `profile_store_find()` (case-insensitive). The prompt text is unchanged so
  `tools/qemu_console_check.py` still recognises it.
- `Makefile`: `check-format-migration` replaces the manual migration checks of
  earlier milestones. `LEGACY_COMMIT ?= 1be8cc9` is built via `git archive`
  into `build/legacy-<commit>/` (requires git history; the pinned commit must
  stay reachable). The new kernel then reads that disk: profile table v2 ->
  v3 with SECADM added, job queue v1/v2 -> v3, and the legacy single job log
  shown by `DSPJOB`.
- Full regression (exit 0, about 4.8 minutes): all earlier targets plus
  `check-format-migration`.

### Earlier milestone: CALL steps in command scripts (2026-12-05)

- `kernel/kernel.c`: `script_call()` loads a catalog ELF with
  `vscsi_load_program()` into the normal staging area and runs it with
  `user_program_run()` as the signed-on profile, from inside the script job.
  Program output already flows through `console_write_bytes`, so the script's
  capture records it (including the kernel's launch diagnostics). A failing,
  non-zero, or unknown program stops the script with status 3. If a program's
  cleanup fails, the script stops and `RUNJOB` halts the system, matching
  what the main loop already does for directly run programs
  (`job_queue_select` now returns 0 for "halt", and the RUNJOB branch passes
  0 through).
- `Makefile`: `make check-script-call` (one boot: passing, failing, and
  unknown `CALL` steps; a direct `CALL` afterwards still works).
- Full regression (exit 0): all earlier targets plus `check-script-call`.

### Earlier milestone: command-script batch jobs (2026-12-05)

- `kernel/kernel.c`: `SBMJOB SCRIPT lib/name` (queue flag `JOB_FLAG_SCRIPT`;
  name must fit the 15-character queue/log field; the object must be readable
  at submit and is read again with the job's authority at run). `RUNJOB` runs
  scripts inline through `script_dispatch()`, an allow-list of non-interactive
  commands plus `SNDMSG`. Console output is mirrored into a 2 KiB capture
  buffer while the script runs (`console_write_bytes` hook) and saved with the
  new `job_log_save_record()`; log flag 4 marks script jobs and `DSPJOB` shows
  "(script)". Exit status 0 = all dispatched, 1 = stopped at a disallowed
  command, 2 = unreadable script. Dequeue happens only after the log is saved
  (same at-least-once rule as programs).
- Fixed four pre-existing `console_write_bytes` calls whose hard-coded length
  did not match the literal (two printed a stray NUL, e.g. the extra space
  before the first `WRKLIB` entry; two cut "Could not save password." short).
- `tools/qemu_console_check.py`: responses may now be up to 95 characters
  (the console command limit) instead of 64, so tests can type long commands.
- `Makefile`: `make check-command-script` (two boots; choices are
  single-quoted because scripts contain `;`).
- Full regression (exit 0, about 4.3 minutes): all earlier targets plus
  `check-job-control` and `check-command-script`.

### Earlier milestone: job control for pending jobs (2026-12-05)

- `kernel/kernel.c`: queue record format 3 (`O4QUE003`, 24-byte entries with a
  flags word, `JOB_FLAG_HELD`); v1/v2 load with no flags and are rewritten as
  v3. `HLDJOB`/`RLSJOB`/`ENDJOB <id>`; `RUNJOB` takes the oldest non-held job
  and says so when everything is held; `WRKJOBQ` shows READY/HELD and
  `(none)`; `DSPJOB <id>` reports pending status. Completed-job removal is now
  by job ID (it used to assume the first entry), since a held job can sit in
  front of the one that ran.
- Pitfall found and documented in the code: a `static const char *const`
  table of strings printed nothing, because the kernel runs relocated and
  initialized pointer data is not adjusted. Use literals at the call site.
- `Makefile`: `make check-job-control` (two boots).
- Full regression (exit 0, about 4 minutes): the previous milestone's
  command list plus `check-job-control`.
- Manual migration check: two jobs queued by the HEAD commit's kernel, then
  the new kernel listed both READY, held job 1, and `RUNJOB` ran job 2.

### Earlier milestone: kernel-only SYSTEM namespace, WRKOBJ owners (2026-12-05)

- `kernel/object_store.c`: `is_kernel_name()`; every `*_as` call with a
  non-zero user ID gets -13 for `SYSTEM/` names, and `list_as` omits them.
  New kernel-only `object_store_put_owned(owner, ...)` creates an object
  attributed to a profile without going through that profile's access check.
- `kernel/kernel.c`: job queue/log reads use kernel access (user ID 0) and
  writes use `put_owned`, so bookkeeping stays attributed to the profile (and
  `DLTUSRPRF` still discards it) while programs cannot reach it. Existing
  disks need no migration: old bookkeeping objects are already owned by the
  profile. `WRKOBJ` prints owner and size; `WRKOBJ *ALL` (administrators) lists
  every object with `*KERNEL` and `*RETIRED:<id>` owner labels.
- `apps/mi/system_probe.c` (new MI program) and `make check-system-namespace`.
- `tests/object_store_compaction.c`: SYSTEM guard checks.

Verification (exit 0, about 3.6 minutes):

```bash
make check-boot check-command-shell check-job-queue check-job-log \
  check-password-change check-sequential-jobs check-object-storage \
  check-object-store-model check-profile-store-model check-profile-admin \
  check-object-lifecycle check-system-namespace check-user-abi && git diff --check
```

### Earlier milestone: object lifecycle and safe profile deletion (2026-12-05)

- `kernel/object_store.c`: `object_store_get_owner()` and
  `object_store_reassign()` (kernel-only, one atomic PUT record with the new
  owner and optionally a replacement value; library markers need that because
  their value embeds the owner ID). **Bug fix:** `set_authority_as` copied the
  object into `compact_value`, which compaction also uses as scratch; when the
  authority change landed on a full bank, the retried append wrote the last
  compacted object's bytes. Rewrites now use a separate `rewrite_value`
  buffer. The new model test reproduces the bug against the old code (it read
  back "bravo" instead of "alpha") and passes with the fix.
- `kernel/kernel.c`: `DLTOBJ`, `DLTLIB`, `CHGOBJOWN` (owner or security
  administrator; library markers only via `DLTLIB`; nothing in `SYSTEM/`);
  `CRTLIB SYSTEM` refused; `DLTUSRPRF` rewritten: surveys every owned object
  first, refuses with no option while libraries/objects remain, `DLTOBJ`
  deletes them (refused if an owned library holds another profile's objects),
  `CHGOWN profile` transfers them, `SYSTEM/` bookkeeping (job queue/logs) is
  always deleted, ordinary objects go before library markers, and the profile
  entry is removed last so a rerun completes an interrupted delete.
- `kernel/profile_store.c`: `profile_store_is_last_admin()` precheck.
- `tests/object_store_compaction.c`: rewrite-during-compaction regression for
  both authority change and ownership transfer, plus transfer semantics.
- `Makefile`: `check-object-lifecycle` (five QEMU boots on one disk).
- README and plan updated.

Verification for this milestone (exit 0, about 3.5 minutes):

```bash
make check-boot check-command-shell check-job-queue check-job-log \
  check-password-change check-sequential-jobs check-object-storage \
  check-object-store-model check-profile-store-model check-profile-admin \
  check-object-lifecycle check-user-abi && git diff --check
```

### Previous milestone: profile administration (2026-12-05)

Profile administration and recovery, the plan's "Immediate next step 2".

- `kernel/profile_store.c`: profile table format 3 (`O4PROF03`). Entries add
  flags (`SECADM`, `DISABLED`, `PWDEXP`) and a consecutive failed sign-on
  counter; the header adds a persistent next-user-ID counter so a deleted
  profile's ID is never reused (reuse would hand its orphaned objects to the
  new profile). Up to 8 profiles. New disks get `STUDENT` 1000, `GUEST` 2000,
  and `SECADM` 100 (group 1). Formats 1 and 2 migrate on load, keep their
  password verifiers, and gain `SECADM` without a password; the boot log says
  "Profiles migrated; SECADM administrator added". Every mutation snapshots the
  table and rolls back if the object-store write fails. New APIs: find by
  name/ID, create, delete, reset password (expired), enable/disable, record
  sign-on result. The last enabled administrator cannot be disabled or deleted.
- `kernel/kernel.c`: sign-on refuses disabled profiles, counts bad passwords
  (three in a row disables a non-administrator; administrators are never
  auto-disabled because they are the recovery path), and forces an expired
  password to be replaced with a different one. New commands listed above;
  administrators cannot disable or delete themselves, and `RESETPWD` on
  yourself is refused (use `CHGPWD`). The new/confirm password prompt is now
  one helper shared by `CHGPWD`, expired sign-on, `CRTUSRPRF`, and `RESETPWD`.
- `kernel/object_store.c`: `object_store_count_owned()` so `DLTUSRPRF` reports
  how many objects it leaves behind.
- `include/open400i.h`: profile flags, constants, struct fields, prototypes.
- `tests/profile_store_model.c`: host model extended to creation rules,
  lockout, administrator exemption, reset/enable, last-admin protection, ID
  non-reuse, write-failure rollback, table limit, and v2 migration.
- `Makefile`: new `check-profile-admin` target (four QEMU boots on one disk).
- `README.md`, `docs/plan.md`: documented commands, rules, and limits.

### Verification (run 2026-12-05 on this machine, QEMU 10.2.1)

Before any edits, the existing suite passed on the inherited working tree
(`check-command-shell check-job-queue check-job-log check-password-change
check-sequential-jobs check-object-storage check-object-store-model
check-profile-store-model`, exit 0).

After the change, this passed with exit 0 in about 2.5 minutes:

```bash
make check-boot check-command-shell check-job-queue check-job-log \
  check-password-change check-sequential-jobs check-object-storage \
  check-object-store-model check-profile-store-model check-profile-admin && \
  git diff --check
```

`make check-user-abi` also passed. The host model prints
"Profile seed, reload, password, admin, lockout, rollback, migration, and
checksum checks OK".

Manual migration check (not a make target): a disk was seeded, the HEAD
commit's kernel (format 2) was built from `git archive HEAD` in a scratch
directory and used to enroll `STUDENT` and run one job, then the new kernel
booted the same disk. It printed the migration message, accepted the old
password, showed the old job log via `DSPJOB`, and listed `SECADM` with
password `NOT SET` and next user ID 3000.

### Known limits

- The kernel runs with MSR[SF] clear (32-bit mode outside interrupts); the
  timer is only a boot smoke test, and nothing is preemptive yet.

- Seeded profiles, including `SECADM`, get their password from whoever first
  reaches the console. If every administrator password is lost there is no
  recovery short of re-initialising the disk.
- Profiles deleted by the previous milestone's kernel left orphaned objects;
  an administrator can now remove or reassign them with `DLTOBJ`/`CHGOBJOWN`.
- `SYSTEM/` objects created by programs on older kernels (if any) remain,
  attributed to that profile; administrators can see them with `WRKOBJ *ALL`
  but console commands refuse `SYSTEM/` names, so they cannot remove them.
- No password rules beyond 4-64 characters, no password history, no audit
  log. The sign-on list still shows every profile name (a learning aid; a
  real sign-on screen would not).
- Migration to format 3 is one-way; older kernels reject the new table.
- These command names borrow IBM i vocabulary for learning; behavior is a
  small original subset, not IBM i's user-profile or special-authority model.
- Jobs are still synchronous, one at a time, at-least-once on crash.

### Suggested next work

Updated 2026-12-06. The user wants RPG and COBOL left until the end, after
the remaining OS milestones; do not start them earlier.

0. M3 gaps: save files larger than one object, or saving several
   libraries; crash points between the several object puts of one
   command (profiles, job queue and audit all sit on single atomic puts).
1. M4 gaps: jobs running at the same time (needs a full saved-register
   frame and a second context; the timer already interrupts and resumes),
   inquiry replies from another session or a reply list, message text
   and data behind the message IDs, severities.
2. M5: time/timestamp fields, packed decimal, files over one 16 KiB object, record
   locks once jobs overlap; later SQL and networking (virtio-net).
3. M1 gaps: queued (overlapping) disk I/O; machine-check recovery.
4. M6/M7: 5250-style screens, hardening and release.
5. Last: the RPG subset compiler and COBOL (GnuCOBOL is not installed).
6. Keep `docs/storage-formats.md` current whenever a record format changes.

When testing, use targeted `make check-*` targets. `make run` uses the persistent
`build/open400-data.img`; QEMU checks create their own disposable images. The
PowerPC cross-toolchain and `qemu-system-ppc64` are required. Update this handoff
file after significant changes so the next continuation starts from verified
state.
