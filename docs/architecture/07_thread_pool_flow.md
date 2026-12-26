# 7. Thread-Pool Execution Flow

Bounded-queue worker pool and backpressure architecture preventing unbounded memory growth under bursty client load.

```mermaid
flowchart TD
    ACC["TcpServer::accept_loop() (poll + accept)"]
    CONN{"ConnectionManager active < max_connections?"}
    REJ_CONN["Send UNAVAILABLE & close fd (inc rejected_requests)"]
    SUBMIT["ThreadPool::try_submit(handle_client)"]
    QCHK{"Bounded queue size < max_queue_size?"}
    REJ_Q["Send UNAVAILABLE & close fd (backpressure)"]
    ENQ["Push task under mutex, notify_one(not_empty_)"]
    WORK["Worker Threads 1..K (wait on not_empty_)"]
    EXEC["Dequeue task, notify_one(not_full_), run RequestRouter"]
    SHUT{"shutdown(drain) triggered?"}
    DRAIN["Drain queued tasks, join all workers cleanly"]

    ACC --> CONN
    CONN -->|"No"| REJ_CONN
    CONN -->|"Yes"| SUBMIT --> QCHK
    QCHK -->|"No (Queue Full)"| REJ_Q
    QCHK -->|"Yes"| ENQ --> WORK --> EXEC
    EXEC --> SHUT
    SHUT -->|"No"| WORK
    SHUT -->|"Yes"| DRAIN
```
