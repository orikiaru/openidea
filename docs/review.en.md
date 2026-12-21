# CoroStack Code Review Standards

[简体中文](review.md) | English

Follow a real call through to completion. What does the application receive on success, suspension, failure, and shutdown? Who still holds resources and who can still change the result? For application interfaces, also check each applicable constraint in [Application Pitfalls and Acceptance Criteria](review-pitfalls.md).

## 1. Define the Scope

| Request | How to identify what to review | Record in the report |
| --- | --- | --- |
| Review commits or local changes | Record the branch and HEAD. Compare the base and target for a commit range. For local changes, inspect staged, unstaged, deleted, and relevant new files separately, then inspect affected callers | Actual base and target, whether the working tree is included, and whether findings are new, regressions, or pre-existing |
| Review the whole repository | Inventory entry points by subsystem below. Follow actual calls across directories, including generators, configuration, and test fixtures. For third-party libraries focus on project wrappers, ownership, and error boundaries | Representative chains followed in each subsystem, evidence, and omissions. Identify sampled code as sampled |
| Pre-commit self-review | Reinspect the actual diff to be committed and check the version tested, generated artifacts, documentation, and case registration. Revalidate affected parts if the last change affects assertions or behavior | Final version or working-tree diff, passed cases, and failed or missing environments |

Start a whole-repository inventory at the following entry points. For changes to shared facilities, return to at least one real business entry point that uses them.

- **Scheduling and foundations.** Startup, shutdown, poll, thread pool, coroutines, blocking tasks, timing wheel, and platform wrappers.
- **Networking and protocols.** Listening, Channel, Session, session managers, send and receive buffers, generators and codecs, RPC, one-way messages, service discovery, and routing.
- **External services.** HTTP clients and servers, ordinary and streaming routes, middleware, WebSocket, Redis and leases, databases and transactions, log clients, and logd.
- **Delivery and usage.** Example calls, configuration and defaults, build and platform dependencies, sources of generated files, regression entry points and exit conditions. Consult [fix history](fixed.md), [current to-dos](../todo.md), and [future plans](../todonext.md), then compare with the current version.

## 2. Follow the Call Yourself

The lead reviewer owns key call chains, case design, and assertions. Builds, regressions, log collection, and documentation updates may be delegated. On return, the lead checks the code version, entry point, key original output, and exit status, and personally reads how the fixture creates the target ordering. Divide work according to the [repository's agent rules](../AGENTS.md).

1. **Start at the public entry point.** Find the real caller and record arguments, defaults, results, and error handling. Then inspect the object actually receiving the arguments, its thread, locks, and borrowing lifetime. For a new public API, write a successful and a failing call and check whether the caller must manipulate internal queues, sid, tokens, or manually maintain framework state to use it correctly.
2. **Follow every ownership transfer.** For queues, timers, callbacks, coroutine suspension, and cross-thread dispatch, find registration, wakeup, timeout, cancellation, and destruction. Record who owns inputs, outputs, and connections at each point and who may decide completion. Follow background work that continues after return through to its end.
3. **Reverse two events that could change the conclusion.** Examples include response and timeout, final body data and FIN, old session release and new session takeover, and lease expiration and late release. Check what the first event writes and why the second may still modify it. Check the original request, subsequent requests, and shutdown separately.
4. **Return to the business result.** Inspect the status code, body, output, or side-effect count actually seen by the caller. Follow failure branches to distinguish failure to initiate, queued, possibly delivered, acknowledged, and written to storage. Place the assertion at the stage whose success is required.
5. **Check diagnostics and compatibility.** Can a failure be located using the original cause, stage, session, or call identifier? Avoid logging credentials or complete payloads. Check existing configuration, old data, protocol field numbers, external JSON keys, and output semantics relied on by callers. Code organization, class encapsulation, project locks, single inheritance, naming, and generators must follow the [development standards](develop.en.md) and [key rules](09-key-rules.md).

## 3. Turn Suspicions into Decisive Cases

First state which assertion must fail under the old behavior. Trigger testable suspicions through normal project entry points. When fixing, try to observe the old version fail as expected with the same input before verifying the new version. For timing that is difficult to reproduce reliably, document the code evidence, missing events, and limits of the evidence.

| What to prove | How to decide |
| --- | --- |
| Disconnect, half-close, slow reading, send backpressure | Use real sockets. First prove that the peer has received or sent up to the intended point, then disconnect or resume reading. Compare the original request's content, order, and count byte by byte or by message sequence number, and check the return code |
| Exactly-once completion and release of old state | Identify the old object using a request number, generation, callback count, or resource release marker. Then independently verify that a new connection or request works |
| Input rejection, capacity limits, partial failure | Cover within the boundary, exactly at the boundary, beyond it, and recovery. Check the precise error reason, outputs, and side effects before and after failure. For batch calls assert the count first, then check each identifier, status, and result to prevent an empty loop from passing |
| Actual blocking and asynchronous scheduling | Use real synchronous waiting for blocking work and observe poll or another task progressing during the wait. Add observable gates for critical ordering; a timeout is only an upper bound for test exit |
| External state changes | Check Redis owners and subsequent leases, read back actual MySQL rows and rollback results, and inspect actual records in the target log file. Successful startup, a PASS line, or a nonzero exit code alone does not prove the target behavior |

**Existing example.** The WebSocket inbound queue regression holds the consumer, fills the queue, and waits for Pong on the same connection to confirm that the parser passed the last data message. One group then releases the consumer and checks the count. Another sends one more message and checks the close code and the waiting receiver. The outbound case delays client reads, compares each accepted message, retries the rejected message, and finishes only after reading a normal Close. This distinguishes data still in the kernel buffer from a business queue that has actually reached its limit. [Real connection fixture](../tools/regression/test_websocket_queue.py) · [Server cases](../modules/webserver/src/test_websocket_queue.cpp)

The [testing standards](testing.md) define regression entry points and pass conditions for each lane. Behavioral changes normally run four lanes, single-threaded and multithreaded on native Windows and Linux. Only pure logic explicitly independent of threading may run one mode per platform, with the reason recorded. Validate coroutines, scheduling, suspension, thread constraints, and real I/O ordering in the relevant modes. Review reports must distinguish source inspection, actual runs, and environmental blockers.

- Run scenarios through project test entry points. Before and after each lane, clean processes by ownership with `python tools/kill_test_procs.py`, adding `--lane` for parallel runs. Record configuration, thread mode, case name, exit status, and business assertions. Report cleanup failures too.
- When claiming a full run, check the four test managers and the cases the matrix actually ran. Database features require real MySQL, which `--case all` does not include. Explicitly use the matrix's `--mysqld` or the [database regression entry point](../tools/run_mysql_regression.py). Update the [full-run record](lasttesting.md) according to the testing standards.
- Performance conclusions must state workload, same-machine baseline, build, and thread mode. Separate actual task execution from queuing, wakeup, and business recovery. Preserve sample counts and percentiles when explaining tail latency. Protocol dispatch measurements must also consider compilation cost. See the [measurements](pb-dispatch.md).

## 4. Write the Conclusion

**Separate evidence from severity.** Findings may be labeled reproduced, certain from code, pending verification, ruled out, or accepted/deferred. Confirmed UB or lifetime errors can be proved through complete ownership and event ordering without waiting for a crash. Historical reports, commit descriptions, and scanner hits are only starting points for investigation. When an existing safeguard applies, explain its conditions and remaining limits. If there are no confirmed issues, say so directly.

Set priority based on actual consequences and reachability. P1 covers high-impact issues such as data errors, duplicate writes, crashes, permanent hangs, and cross-request mismatches. P2 covers reachable functional or stability defects with limited impact and a recovery path. P3 covers low-impact usability or diagnostic improvements, or efficiency improvements supported by measurements. Identify affected callers and recovery for each finding. Preferences, theoretical performance differences, and designs already deferred do not count as confirmed defects.

Review results can use these four items directly.

- **Scope**　Base and target versions, included local changes, and call chains actually followed.
- **Confirmed issues**　For each, give priority, trigger, clickable code location, expected and actual business results, evidence, minimal fix direction, and regression assertion.
- **Validation record**　Platforms and thread modes, entry points actually run, key output, and exit status. If reproduction fails, also state the conditions covered.
- **Not covered / accepted**　Identify untested event orderings or environments and conclusions that follow existing decisions. Link to plans when necessary.

When a review finds issues needing disposition, deliver the conclusion together with a set of individual multiple-choice questions as required by [give options for user decisions](../AGENTS.md#要用户拍板就给选项). Execute already authorized fixes within their actual scope. Before adding a long-term pitfall rule, check the current implementation, public contract, and assertions that distinguish success from failure, then update the relevant topic and review entry point.
