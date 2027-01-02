How the library works, in two pictures. For the organisation of the code, see
[ARCHITECTURE.md](https://github.com/Zentetsu/IRONbark/blob/main/docs/ARCHITECTURE.md).

## On one machine
A topic is a **shared memory**: a piece of memory that several programs of one machine can read and write. It is made with
[SharedMemory](https://github.com/Zentetsu/SharedMemory).

```mermaid
flowchart LR
    subgraph machine
        M["program monitor<br>(host)"] <-->|read, write| B[("topic battery<br>(shared memory)")]
        D["program display<br>(guest)"] <-->|read, write| B
    end
```

* **The programs never talk to each other.** They meet in the shared memory. Nothing wakes a program when a value changes.
* **The host creates the shared memory**, and it ends with the host. That is the only difference with a guest.
* **A guest opens it by its name**, and gets the fields that the host declared.
* **A read is whole**: never half of an old value and half of a new one. SharedMemory takes care of that: see
  [how it works](https://github.com/Zentetsu/SharedMemory/wiki/How-it-works).
* **IRONBark runs nothing in the background** in the program: no thread. It looks for an absent host when the program makes
  a call.

## On two machines
A shared memory can't be seen from another machine. The bridge makes a copy of it there.

```mermaid
flowchart LR
    subgraph robot
        M["program monitor<br>(host)"] <--> B[("topic battery")]
        B <--> R[bridge]
    end
    subgraph laptop
        L[bridge] <--> C[("copy of battery")]
        C <--> D["program display<br>(guest)"]
    end
    R <-->|network, TCP| L
```

1. `display` asks for `battery`. The topic is not on `laptop`: the library leaves the name in a small shared memory that
   the bridge reads.
2. The bridge of `laptop` asks the other bridges of the group. The bridge of `robot` answers, and sends the definition of
   the topic, then its values.
3. The bridge of `laptop` makes the copy. `display` finds it at its next call, as it finds a host that has just started.
4. Then only the fields that changed are sent, in both directions.
5. When no node of `laptop` uses the topic any more, the sending stops.

The node knows nothing of this: it reads a shared memory of its own machine. The bytes that the bridges exchange are in
[the specification of the protocol](https://github.com/Zentetsu/IRONbark/blob/main/docs/spec/4%20-%20Remote%20Protocol.md). How to set it up:
[Several machines](Several-machines.md).
