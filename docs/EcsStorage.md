# ECS Storage and the Job System

This note records why Pikzel uses EnTT's sparse-set storage rather than an archetype ECS, and how the scene layer is shaped so that the job system can work over it without revisiting that choice. The scene layer itself is described in [Scene.md](Scene.md), and the job system in [JobSystem.md](JobSystem.md). The note was written before the job system existed; [Where things stand](#where-things-stand) says which of its decisions have since been carried out.

## The two storage models

An ECS has to decide how components are laid out in memory. Two designs dominate.

**Sparse sets** (EnTT). Each component type has its own pool: a dense array of components, a parallel dense array of the entities that own them, and a sparse array mapping an entity to its index in the dense arrays. Adding or removing a component touches one pool and moves nothing else. Iterating a single component type walks a dense array. Iterating several types walks the smallest pool and looks each entity up in the others, which is a random access per entity per extra component. EnTT's *owning groups* remove that cost for a chosen set of components by keeping their pools sorted together, but each component can be owned by only one group, and the fast path applies only to queries that match the group's set.

**Archetype tables** (Flecs, Unity DOTS, Bevy, Unreal Mass, gaia-ecs). Entities with exactly the same set of components are stored together in a table, one column per component type. A query over several components finds the tables whose set includes them and walks each table's columns linearly, so multi-component iteration is always dense. The price is paid on structural change: adding or removing a component moves the entity to a different table, copying all of its components, which also invalidates pointers to them. Many distinct component combinations produce many small tables, which erodes the iteration advantage.

| | Sparse set (EnTT) | Archetype tables |
|---|---|---|
| Add or remove a component | Cheap, nothing else moves | Entity moves tables, all components copied |
| Iterate one component type | Dense | Dense, with a hop per table |
| Iterate several component types | Smallest pool, random lookups into the rest (unless an owning group covers the query) | Dense, table by table |
| Natural unit of parallel work | None; index ranges are cut by the caller | The table, or a fixed-size chunk of one |
| Stable component pointers | Available | No |
| Many component combinations | No cost | Fragmentation into small tables |

## What a job system needs from storage

A job system can exploit parallelism in an ECS at three levels, and they place very different demands on storage.

1. **System-level parallelism.** Systems whose sets of read and written components do not conflict run at the same time. The scheduler only needs each system's declared access; it never looks at storage. This works identically on either model (EnTT even provides `entt::organizer` to build such a graph). For an engine with many heterogeneous systems, this is where most of the available parallelism is.

2. **Data parallelism within a system.** One system's query is split across workers. Archetype storage hands out chunks directly. With EnTT the driving pool is split into index ranges and each worker filters its range; this is correct and simple, but multi-component queries keep their scattered lookups, and the load can be uneven when the filter rejects many entities. This is the one level where archetype storage has a clear advantage.

3. **Per-chunk pipelining across systems.** A downstream system starts on a chunk as soon as the upstream system has finished *that chunk*, rather than waiting for the whole system. This requires chunks with an identity that is stable across systems, which in practice means archetype storage, and the scheduling machinery it requires is substantial.

Both models need deferred structural changes once systems run in parallel: an entity cannot gain or lose components while another thread is iterating the affected storage. Archetype storage needs this more urgently, because a move invalidates the iteration itself, but the requirement applies to both.

## Pikzel's workloads

The decision should follow the work the engine actually does:

- **Animation and IK** do substantial work per character, and pose data lives in buffers rather than in small components. Per-entity cost dominates, so iteration locality hardly matters, and index-range splitting is sufficient.
- **Physics** runs inside the physics library, which has its own internal parallelism. The ECS only exchanges transforms with it at the subsystem boundary.
- **AI** (behaviour trees, utility scoring) is again heavy per agent.
- **Transform hierarchies** need parent-before-child ordering. EnTT can sort a pool by hierarchy depth; Flecs offers cascade queries. Either works.
- **Render extraction** gathers renderable data from thousands of entities, not millions.
- **The editor and scripting** add and remove components frequently and rely on stable entity handles, which suits sparse sets.

The profile archetype storage is optimised for (very large numbers of homogeneous entities iterated by short loops) is not the typical shape of these workloads. Where it does occur, such as particles or crowds, it is usually better served by a dedicated system with its own data layout than by the general ECS.

## Alternatives considered

- **Flecs.** Mature and fast, with relationships, a query language and tooling. It is also a framework that owns scheduling, with its own pipeline, phases and worker threads. That overlaps with the job system Pikzel intended to build (and since has), makes it harder to keep ECS details inside the scene layer, and its large C core is a poor fit for the codebase's educational goal.
- **gaia-ecs.** A smaller C++ archetype ECS with chunks and a job system. Less proven, with a narrow maintainer base.
- **A custom archetype ECS.** High educational value and a reasonable size (tables, transitions between them, query caches, command buffers), but a real diversion from the engine's stated focus areas. Worth reconsidering only if measurement justifies it.

EnTT's own weakness is that its heavily templated internals are hard to read. That matters less than it might, because engine code should reach EnTT only through the scene layer.

## Decision

Use EnTT, and shape the scene layer so that the storage choice stays contained:

1. **Keep EnTT behind `Scene` and `Entity`.** Systems query through a narrow engine API rather than calling `registry.view<>` throughout the codebase.
2. **Systems declare their component access**, reads and writes, up front. This is the input a job scheduler needs, and it is independent of storage. Dependencies between systems are then derived from declared data access rather than written by hand.
3. **Route structural changes through command buffers** from the start, even before anything runs in parallel.
4. **Introduce parallelism in stages.** First run non-conflicting systems concurrently. Then add a parallel-for over a query's index ranges. Do not attempt per-chunk pipelining.
5. **Revisit only on evidence.** If profiling shows multi-component iteration to be a bottleneck, first try an owning group for the hot query. Replacing the storage with an archetype implementation behind the same API is the last resort, and points 1 to 3 are what keep that option open.

## Where things stand

The job system now exists (see [JobSystem.md](JobSystem.md)), and the decisions above have played out as follows:

1. **EnTT is behind `Scene` and `Entity`**, as planned.
2. **Component access is declared** by the template arguments of `Each` (see [Scene.md](Scene.md#queries-declare-what-they-read-and-write)). No scheduler reads it yet: `World`'s steps run one after another, each depending on the last, so there are no systems to run side by side (see [Counters, not task graphs](JobSystem.md#design-decisions)).
3. **Command buffers have not been added.** Structural changes during iteration are still not allowed, and parallel jobs make none.
4. **Parallelism came within systems first**, the reverse of the order planned. Animation splits its characters into index ranges with `ParallelFor` (see [Animation.md](Animation.md#threading)), and Box3D spreads its steps over the job system itself. Index-range splitting has been sufficient, as expected for per-character work.
5. **No owning groups or storage changes** have been needed so far.
