# Optimization Ideas

This file lists 200 possible speedup ideas that are intended to stay within the project constraints from `instructions.txt`.

Assumptions for every idea below:

- output must remain equivalent to the provided `ribs.csv`
- BGP preference rules, single-hop peer propagation, and ROV behavior must not change
- the final solution must stay within 2 CPUs and 8 GB RAM
- every change should be kept only if profiling shows a real win

## Graph Input And Parsing

1. Reuse a single large parse scratch arena per worker instead of growing many small vectors.
2. Parse integers with a branch-light custom scanner specialized for CAIDA rows.
3. Avoid materializing temporary `std::string` objects while parsing graph lines.
4. Replace generic delimiter handling with two fast paths: whitespace format and pipe format.
5. Detect the dominant file format from the first non-comment line and specialize the rest of the parse.
6. Skip comment and empty-line handling with a vectorized byte scan instead of per-character branching.
7. Precompute chunk boundaries using newline indexes to reduce boundary-fixup work.
8. Use larger parse chunks so worker startup overhead is amortized on big files.
9. Use smaller parse chunks on medium inputs to improve load balance between the two allowed CPUs.
10. Reserve edge vectors from file size heuristics instead of fixed defaults.
11. Keep provider-customer edges and peer edges in separate contiguous buffers from the beginning.
12. Deduplicate identical edges during parsing before graph construction begins.
13. Reject malformed lines as early as possible to avoid wasted downstream work.
14. Encode relationship type as a byte during parsing and postpone richer interpretation.
15. Parse directly into dense integer edge structs instead of `std::pair<int, int>`.
16. Use `posix_fadvise` with sequential-read hints for large graph files.
17. Use `madvise` on mapped graph pages to guide the kernel toward sequential access.
18. Batch worker merge steps so partial vectors are concatenated with fewer reallocations.
19. Compress parse worker results into one pre-sized destination vector per edge type.
20. Store parsed ASNs in unsigned 32-bit fields if all later code can accept that type.

## Graph Construction

21. Replace repeated `unordered_map` insertions with a dense presence bitmap plus one final object creation pass.
22. Build a sorted unique ASN list first, then allocate nodes in one contiguous block.
23. Use a slab allocator for `AS` objects so node creation touches fewer heap pages.
24. Separate immutable topology storage from mutable policy state to improve cache locality.
25. Pack provider, customer, and peer counts into narrower integer types when safe.
26. Fuse degree counting and max-ASN discovery into one pass over parsed edges.
27. Build adjacency arrays with prefix sums instead of repeated `push_back`.
28. Store all adjacency targets in one flat edge array plus offsets per node.
29. Split topology into structure-of-arrays form for the fast path and avoid back-conversion.
30. Build the dense topology directly from parsed edges without first populating a heavyweight object graph.
31. Delay creation of nodes that never appear in announcements or ROV files until after parsing.
32. Create a remapped dense node ID space ordered by active ASN set instead of raw ASN values.
33. Sort adjacency lists by dense node ID to improve later traversal predictability.
34. Remove duplicate peers and duplicate provider-customer edges before finalizing topology.
35. Detect self-loops during graph build and fail immediately instead of letting later stages see them.
36. Build provider and customer adjacency simultaneously from one edge record to reduce cache misses.
37. Use two-pass topology finalization: count first, wire second, never resize in the second pass.
38. Precompute node degrees into a compact metadata array used by both hierarchy and simulation.
39. Reserve `nodes` based on observed ASN count rather than a fixed guess when datasets differ a lot.
40. Reuse graph-construction temporary buffers across runs in the benchmark helper.

## Cycle Detection And Hierarchy

41. Run cycle detection and rank construction in one combined pass instead of two conceptually separate traversals.
42. Store indegrees in a dense vector indexed by remapped node ID rather than ASN.
43. Reuse the same queue buffer for Kahn traversal and later rank building.
44. Pre-size rank vectors from per-rank counts gathered in a lightweight first pass.
45. Materialize ranks as flat node arrays plus offsets instead of nested vectors.
46. Track maximum rank while building hierarchy so later phases avoid scanning for it.
47. Use a ring-buffer queue for hierarchy construction to avoid dynamic container overhead.
48. Keep customer counts in tightly packed arrays owned by the dense topology structure.
49. Assign dense node IDs in topological-friendly order to reduce random access during ranking.
50. Skip storing rank on the object-model node if only the dense simulator needs it.

## Dataset Resolution And CSV Loading

51. Replace generic CSV splitting with a specialized three-column parser for announcements.
52. Parse `anns.csv` with `mmap` instead of `ifstream` for large announcement sets.
53. Intern prefixes while reading `anns.csv` so later seeding never hashes prefix strings again.
54. Parse booleans with a small lookup on first character plus length checks.
55. Pre-size the announcement vector using file-size heuristics before reading.
56. Parse `rov_asns.csv` into a sorted dense vector, then apply policies in ascending node-ID order.
57. When loading a dataset directory, cache the discovered latest CAIDA filename during the run.
58. Avoid trimming by allocation; trim with index ranges over the input buffer.
59. Treat well-formed benchmark CSV rows as a fast path and keep a slower fallback only for malformed input.
60. Merge announcement loading and prefix interning into one pass that also counts seeds per prefix.

## Prefix Representation

61. Replace `unordered_map<std::string, PrefixId>` with a faster flat hash table implementation.
62. Use heterogeneous lookup so string views can probe the prefix table without temporary allocation.
63. Store prefix text in one string arena and map IDs to offsets and lengths.
64. Deduplicate prefix fragments once during load and never reconstruct them during output.
65. Keep per-prefix seed counts to pre-reserve route storage exactly.
66. Use a compact prefix metadata struct containing text offset, length, seed start, and seed count.
67. Sort prefixes by popularity so hot prefixes are simulated in a more cache-friendly order.
68. Group prefixes with identical seed AS sets to reuse parts of the propagation work.
69. Separate IPv4 and IPv6 prefixes into different batches if it reduces branchiness in output formatting.
70. Canonicalize prefix strings once so equal prefixes always compare by ID only.

## Object-Model Policy Path

71. Replace `std::optional<Announcement>` storage with explicit valid bits plus plain arrays.
72. Store only the current best route fields in local RIB arrays instead of a heavier announcement object.
73. Replace vector-of-vectors receive queues with one flat queue plus prefix offsets per epoch.
74. Use small fixed-capacity inline storage for receive queues that are usually tiny.
75. Precompute relationship preference as an integer rank for branch-light comparisons.
76. Split `Announcement` into hot fields and cold fields so route comparison touches fewer bytes.
77. Store AS-path length separately so the comparator never dereferences path storage just to measure length.
78. Replace heap-allocated path ownership in the classic path with intrusive path nodes allocated from an arena.
79. Reuse per-prefix candidate buffers instead of allocating fresh vectors while processing queues.
80. Use a generation counter on receive queues so clearing active prefixes does not touch empty queues.

## Route Comparison And Path Storage

81. Make the best-route comparator fully inlineable and branch-ordered by most selective checks.
82. Compare relationship and path length in a packed 64-bit key before the next-hop tie-breaker.
83. Represent a path as parent links everywhere, not only in the dense fast path.
84. Cache path length and text length in each path link to avoid repeated backward walks.
85. Store path origin or tail metadata directly in the route for faster loop checks.
86. Use an arena for path links sized from a conservative upper bound per prefix.
87. Recycle path-link arenas between prefixes instead of returning memory to the general heap.
88. Avoid rebuilding identical extended paths when multiple neighbors accept the same predecessor route.
89. Intern common path suffixes across prefixes when identical seeds create repeated structures.
90. Use a monotonic allocator for per-prefix route materialization and discard it wholesale after output.

## Fast Simulation Core

91. Build the dense simulator state directly during graph load instead of converting from object nodes later.
92. Replace nested vectors in `DenseNode` with flat adjacency arrays and offset tables.
93. Store providers, peers, and customers in separate global arrays to improve sequential access.
94. Order dense nodes by propagation rank to reduce random accesses during up and down phases.
95. Keep a second ordering by ASN only for output, not for simulation.
96. Precompute whether a node has any providers, peers, or customers to skip empty loops quickly.
97. Use branchless route-update helpers where profiling shows the comparator dominates runtime.
98. Special-case seed routes so origin installation avoids the generic candidate path.
99. Precompute the inbound relationship for each phase instead of passing it through many call sites.
100. Collapse route state into tightly packed arrays: valid bit, relationship, next hop, path head, path length, flags.

## Prefix-Level Scheduling

101. Sort prefixes by estimated work before assigning them to the two worker threads.
102. Use dynamic work stealing between the two CPUs when prefix costs are highly skewed.
103. Batch tiny prefixes together so scheduling overhead does not dominate them.
104. Run very large prefixes alone on one worker while the second worker drains medium prefixes.
105. Use seed count and touched-rank count as cheap heuristics for prefix cost.
106. Separate cold and hot prefixes so one thread is not stuck with all heavy cases.
107. Keep one worker dedicated to simulation and one to output only if overlapped pipelines benchmark faster.
108. Build prefix batches that align with contiguous seed-route storage.
109. Cache prefix scheduling decisions across repeated benchmark runs on the same dataset.
110. Expose a development-only environment variable to tune prefix batch size without changing code.

## ROV Handling

111. Store ROV-enabled state in a dense bitset indexed by dense node ID.
112. Apply ROV policies during dense topology creation so later phases only read a bit.
113. Skip `rov_invalid` checks entirely on prefixes where no seed announcement is invalid.
114. Precompute a per-prefix flag saying whether any invalid route can ever appear.
115. Split seed routes into valid and invalid spans so ROV checks become predictable.
116. Pack `rovInvalid` into route flags rather than a standalone wider field.
117. Avoid creating invalid candidate routes for ROV-enabled nodes when the phase can reject them up front.
118. Store the set of ROV ASNs in dense-node order during policy application to improve locality.
119. Combine ROV and validity checks into one branch in the hot route-install path.
120. Skip ROV machinery entirely in benchmarks where `rov_asns.csv` is empty.

## Propagation Phase Mechanics

121. Encode the three propagation phases as dedicated loops rather than a generic dispatcher.
122. Precompute per-rank spans in dense-node order for up and down traversals.
123. Use phase-specific neighbor arrays so each loop touches only providers, peers, or customers.
124. Cache the pre-peer snapshot in a route-valid bitset plus compact route array instead of full structs if enough.
125. Skip copying unchanged route metadata into the peer snapshot when only a subset of fields matters.
126. Track active ranks per prefix so empty ranks are skipped entirely.
127. Track active nodes per prefix during each phase instead of scanning every node in that phase.
128. Compress active-node lists to dense IDs only and avoid carrying extra metadata.
129. Reuse one active-node scratch vector per worker across all prefixes.
130. Short-circuit prefixes with only one seeded origin and no peers in reachable ranks when safe.

## Loop Prevention And Validity Checks

131. Replace generic path-loop scans with an epoch-mark array indexed by node ID.
132. Reuse a per-prefix visit-mark buffer for loop detection instead of clearing a boolean vector every time.
133. Cache whether a route can possibly loop into a specific phase based on previous ancestry checks.
134. Store a compact ancestor bloom-style filter for early negative loop tests, then verify on rare positives.
135. Use path depth thresholds to skip expensive checks on trivially short paths.
136. Inline the common no-loop case so path walking happens only when necessary.
137. Keep loop-check metadata adjacent to path links for better cache behavior.
138. Reuse route ancestry state across provider and customer phases when the underlying path is unchanged.
139. Detect impossible next-hop self-cases before touching path structures.
140. Avoid validity work for nodes that were never reached in prior phases for that prefix.

## Memory Layout And Allocation

141. Replace many small heap allocations with monotonic arenas scoped to a prefix batch.
142. Allocate route arrays in one contiguous block per worker to reduce allocator contention.
143. Align hot arrays to cache-line boundaries where profiling shows false sharing or split loads.
144. Separate read-mostly topology from write-heavy route arrays to avoid cache pollution.
145. Pad per-worker scratch structures so the two CPUs do not false-share counters.
146. Use `shrink_to_fit` nowhere in hot paths; keep reusable capacity across runs.
147. Cap scratch growth with conservative reuse instead of repeated geometric expansion.
148. Store boolean arrays as bytes or bitsets based on measured tradeoffs, not defaults.
149. Pack route flags into one byte field to reduce total working-set size.
150. Replace nested `std::vector` ownership with custom spans over flat storage in the fast path.

## Output Generation

151. Keep output rows grouped by prefix if that matches the current writer’s estimated-size model best.
152. Precompute exact AS-path text lengths during simulation so output never walks paths twice.
153. Cache rendered AS-path strings for repeated route suffixes when memory budget allows.
154. Use one contiguous path-render scratch buffer per worker instead of growing many strings.
155. Write CSV directly into the mapped output using prefix-specific offsets only once.
156. Use `memcpy` of prebuilt comma fragments and newline fragments instead of repeated character writes.
157. Precompute `asn,` fragments and `,prefix,` fragments separately and reuse them.
158. Emit the CSV header with a fixed literal copy and avoid string construction.
159. Build prefix byte estimates from exact route counts rather than conservative overestimates that grow the file too much.
160. Use worker-local output cursors and one final bounds check per range instead of many small checks.

## Output Ordering And Traversal

161. Precompute the final receiver ASN order once and reuse it for all prefixes.
162. Keep active-prefix receiver lists sorted during simulation so output skips a sort.
163. Store per-prefix touched-node lists so the writer avoids scanning all nodes on sparse prefixes.
164. Use dense full scans only above a measured touched-node threshold, not a fixed guess.
165. Build a prefix-specific receiver bitmap for sparse prefixes and iterate set bits efficiently.
166. Group output work by similar prefix density so each worker follows a more predictable path.
167. Cache path reconstruction stacks across consecutive routes with shared suffixes.
168. Emit single-node paths with a special fast path that avoids the generic join loop.
169. Precompute whether a prefix result is empty and skip all writer setup for it.
170. Keep prefix fragments in the same order as simulation results to avoid extra indirection.

## File And OS Interaction

171. Use `MADV_SEQUENTIAL` or `MADV_WILLNEED` on the output mapping when large writes benefit.
172. Reserve output file space with a tighter estimate so the kernel manages fewer unused pages.
173. Call `msync` only if measurements show it matters for your grading environment.
174. Keep benchmark temporary outputs on a fast local filesystem and avoid slow synced locations.
175. Reuse benchmark output filenames under `/tmp` to reduce directory churn during repeated local tests.
176. Pin the process to two cores during local profiling if your environment is noisy and measurements benefit.
177. Disable expensive terminal logging by default in benchmark runs and keep timing output minimal.
178. Use `std::ios::sync_with_stdio(false)` only where standard streams still matter.
179. Avoid opening and closing helper files repeatedly inside benchmark loops.
180. Add a local profile mode that skips writing the CSV only for internal measurement, but never use it for correctness or submission runs.

## Compiler And Build Strategy

181. Add profile-guided optimization and train it on the provided benchmark datasets.
182. Try `-fno-exceptions` only if you are willing to refactor error handling cleanly and preserve user-facing behavior.
183. Compare `g++` and `clang++` release builds on the same machine; keep whichever wins with identical output.
184. Test `-O2` versus `-O3`; some code patterns regress under heavier optimization.
185. Evaluate `-fomit-frame-pointer` in release mode if your toolchain allows it cleanly.
186. Benchmark different hash-table load factors for prefix maps and any remaining unordered containers.
187. Use thin LTO if it links faster locally while preserving the same runtime quality.
188. Split rarely touched code paths into separate translation units so hot units optimize better.
189. Mark tiny hot helpers `inline` only where profiler evidence shows call overhead remains.
190. Add compile-time constants for dataset-independent thresholds so the optimizer can fold branches.

## Measurement, Correctness, And Search Strategy

191. Add per-stage counters for routes considered, routes installed, and output rows written to explain timing shifts.
192. Measure every candidate on `prefix`, `many`, and `subprefix`; do not trust a single dataset.
193. Keep a one-command regression loop that runs `make test`, `make test_many`, and the benchmark script.
194. Record RAM high-water marks while optimizing so speedups do not silently violate the 8 GB limit.
195. Compare output after every optimization, even when a change looks obviously safe.
196. Tune sparse-vs-dense thresholds from actual benchmark data rather than intuition.
197. Keep separate profiles for graph build, simulation, and CSV writing so bottleneck shifts are visible.
198. Regress only one or two ideas at a time; otherwise wins and losses cancel and hide the cause.
199. Prefer ideas that remove allocations, indirection, and rescans before attempting clever micro-optimizations.
200. Once the main bottleneck moves, rewrite the next hottest data structure around the measured access pattern instead of layering patches forever.
