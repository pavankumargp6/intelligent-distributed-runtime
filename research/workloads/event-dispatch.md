# Phase 4G: bounded event-driven CUDA dispatch

Phase 4F found that persistent execution removed much of the per-job
CUDA setup, but the 1.05-second worker cycle continued to dominate burst
completion time. Phase 4G changes the control plane, not the kernels.

## Configuration and contract

On an isolated, visible NVIDIA GPU, configure the same budgeted dedicated
CUDA worker as in [Phase 4F](persistent-worker.md), with secure V1
authentication and a shared worker secret, and add:

```sh
export IDR_AGENT_EVENT_DISPATCH=1
```

Both binaries must include Phase 4G; the coordinator needs no new switch.
The default (unset or 0) preserves the legacy worker cycle and result
connection. Event dispatch rejects unsupported agent configurations.
It is experimental, standalone-coordinator only; HA rejects waits.
The persistent worker's existing task-sandbox restrictions still apply.

* An authenticated `TASK_WAIT|worker_id|sequence` parks on an idle,
  live, budgeted CUDA registration for at most 1,000 ms. Each connection
  holds at most one wait, and each registration generation at most one.
  A parked waiter owns no lease, slot or device memory.
* The coordinator revisits pending waits after servicing ready sockets,
  before group commit. New submissions or changes in eligibility can
  trigger normal scheduling during that iteration. The same routing,
  priority, resource admission, lease/accept epoch and WAL path grants
  the task. The bounded maintenance poll remains; this is not a new
  epoll scheduler or a guarantee of a particular wake-up time.
* Disconnect, pipelined bytes, stale registration, and re-registration
  invalidate the wait. Deadline yields a signed NO_TASK. If the transport
  fails after dispatch, existing unaccepted-lease expiry handles recovery.
* All opted-in requests carry a 128-bit random request ID encoded as a
  reserved `|@IDR4G:<32 lowercase hexadecimal digits>` payload suffix.
  The existing V1 HMAC covers it; the response echoes the ID inside its
  HMAC-protected payload. Validate the MAC before stripping/validating
  the ID; require exact equality at the worker. Identical signed replays
  still fail the existing replay cache. Distinct same-second heartbeats
  can succeed without a sleep. Neither durable replay protection across
  coordinator restarts nor per-worker identity isolation is added.
* When executing, the agent blocks on the service socket for at most one
  second between heartbeat opportunities, and can report completion
  immediately on its authenticated coordinator connection. Do not take
  another lease after an uncertain result acknowledgement.

This preserves single-slot execution. There is no multi-GPU admission,
GPU-wide isolation, HA support, hard real-time timeout, or security
redesign. The paired comparison combines event waiting and immediate
same-connection result reporting; it cannot attribute the ratio to
either change separately.

## Validation and fixed pilot

```sh
make test-event-dispatch                  # mock/control, no GPU timing
make test-event-dispatch-native CUDA_ARCH=-arch=native
python3 research/workloads/verify_event_evidence.py build/phase4g-native
```

The control suite checks same-second signed heartbeats, identical
replay rejection, bounded idle expiry, duplicate waits, registration
generation cancellation, pipelining, disconnect with no lease, wrong
accept epoch, submission waking an already parked waiter, and rejection
of a correctly signed but incorrectly correlated response. The mock
fault run checks service loss, timeout, incorrect service epoch and
memory admission. Mock records are never physical performance evidence.

Compare the same persistent CUDA service, same 16-MiB device-payload
budget and same named workloads: three vector adds of 262,144 elements,
three reductions of 1,048,576 elements, three square matrix multiplies
at dimension 256. Five new seeds (9201--9205) alternate legacy polling
and event mode order. Each pair runs a fresh coordinator/worker; each task
has a distinct input seed, no warmup and one repeat. The span begins
before the first submit and ends when every terminal event is observed,
after registration; startup-inclusive span is secondary. Record
coordinator monotonic queue, dispatch/result, end-to-end timing in
milliseconds, wall span, and setup/cache evidence. P95 is the maximum
of nine jobs, not a population-tail estimate. Ratios are calculated per
pair before taking their median and range. If the millisecond
denominator is zero, report undefined instead of a fabricated ratio.

The independent verifier requires 90 successful CUDA benchmark jobs,
two successful recovery outputs, 47 separately executed CPU reference
jobs (45 benchmark and two recovery), 30 cache hits per mode, exact
digests, matching IDs/epochs/service PIDs, balanced memory reservations,
nine event dispatches per event trial, no event dispatches in legacy
trials, and no detected correlated transport/auth failure. Separate
service process death and deadline injections must fail the appropriate
task and succeed on the replacement PID. A task over the payload cap
must remain pending. These are process faults, not physical GPU faults.
No performance conclusion is made from a failing or incomplete pilot.
