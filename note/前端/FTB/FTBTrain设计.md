# 两槽 FTB 如何从一次 taken 学习 FetchBlock

## 同一个起点，两种终点

从同一个 `startPC` 进入，某次可能在第一个条件分支就跳走，另一次可能走到第二个条件分支，甚至顺序取满 24 B。FTB entry 保存这个起点已经学到的分支位置、类型和目标。TAGE 对其中的条件分支给出本次方向。FTQ 记下这一次实际走到哪里，提交时只需反馈一个 taken 出口，就能增量更新这张表。

| 已学到的 slot0、slot1 | 预测时如何结束 |
| --- | --- |
| 空、空 | FTB miss，BPU 保留 S1 的预测 |
| 条件 A、空 | A taken 则跳 A，否则顺序取到带宽或页边界 |
| 条件 A、条件 B | A 优先。A 不跳才看 B。两者都不跳，下一块从 B 的下一条开始 |
| 空或条件 A、直接跳转 J | 若 A 提前 taken 则跳 A，否则跳 J |

所以“两个条件分支截断”在这种训练策略下，指第二个**已被 FTB 收录**的条件分支。冷块内可以有多个尚未 taken 过的条件分支。如果前端要求从第一次取指起便在第二条静态条件分支处分块，还需要预译码识别该边界。当前预译码在预测范围中搜索最早的 JAL/JALR，普通条件分支首次 taken 依赖执行结果。[预译码](../../../ansercore/src/frontend/ifu/predecode/PreDecode.scala)

## 现有预测与回传

- S0 用块起点选 bank/set，S1 返回各 way，S2 比 tag。默认 4 bank、4 way、每 bank 每 way 128 set。slot0 的有效位是 `brSlot.valid`，slot1 以 `tailSlot.cfiAttribute` 为 none 表示空。目标由块起点高位、`tarStat` 和低位还原，条件目标使用 12 位低位，直接跳转使用 20 位低位。[参数](../../../ansercore/src/frontend/bpu/ftb/FTBParameters.scala) · [FTB](../../../ansercore/src/frontend/bpu/ftb/FTB.scala) · [目标还原](../../../ansercore/src/frontend/bpu/ftb/FTBHelpers.scala)
- S1 的基础预测来自 UFTB 或顺序取指。S2 将两个 slot 的 offset 交给 TAGE，只要有有效 slot，就按 slot0 taken、slot1 taken、fall-through 的优先级选结果。slot1 有效时，顺序出口等于 `startPC + tailOffset + 1`。slot1 为空时，`sequentialFetch` 最多前进 12 个半字，遇页边界提前结束。S3 还可以用 RAS/ITTAGE 修正间接目标。[BPU](../../../ansercore/src/frontend/bpu/BPU.scala) · [顺序取指](../../../ansercore/src/frontend/FrontendHelpers.scala)
- FTQ 分开保存块信息和预测时的 meta。预译码或后端重定向可以更新块尾。提交出队时，FTQ 将块信息和 meta 一起送给 BPU。现有 `FTBTrain` 只有 `cfiAttribute/endOffset/meta`，BPU 将其 valid 固定为 false，FTB 内部的训练读和写也都关闭。[FTQ](../../../ansercore/src/frontend/ftq/FTQ.scala) · [训练 bundle](../../../ansercore/src/frontend/bpu/ftb/FTBBundles.scala) · [BPU](../../../ansercore/src/frontend/bpu/BPU.scala)

## 在 FTQ 原地修正 meta，再交给 FTB 训练

这条路径在 FTQ 只保存一份槽内容。预测时记录 SRAM 输出的 `brSlot/tailSlot`。predecode 对本次有有效指令数据且能确定指令边界的位置做静态核对。任一有效旧槽被证实有误，就在本 FTQ 项清掉两个旧槽的有效性（`brSlot.valid := false`，tail 属性置 none），从空项重建。对同一拍新确认的 JAL，再写入它的结束半字 offset、属性和静态目标，新 tail 有效。即使条件分支本次未 taken，也要把这次修改带到提交，因此 FTQ 另记 `pdChanged`。若只清除了 FTQ 中的槽，且本次没有新分支可插入，S0 直接消费请求，保留 SRAM 原项。

若建项时已检查到 offset 8，且 8 是块内第一个无条件跳转，JAL@8 当时就会成为 tail。同一份代码、同一覆盖范围下，一个正确建好的条目不会等以后才补这个 JAL。当前 PreDecode 只从 `idx <= maxOffset` 的完整指令中选择第一个 JAL/JALR。若首次预测就在 offset 2 结束，offset 8 尚未参加这次 tail 选择。设计若要求创建时搜索整个有效取指窗口，可以扩大建项检查范围，同时保留本次动态取指终点。[范围选择](../../../ansercore/src/frontend/ifu/predecode/PreDecode.scala)

提交端可以把 `startPC`、修正后的 `meta`、`pdChanged` 和一个可选的实际 taken 条件分支 `(endOffset, target)` 交给 FTB。FTB 以 meta 为底稿合并该条件分支，依指令顺序保留到第二个条件分支或第一个无条件跳转。预译码修正后仍有有效槽，或本次实际 taken 需要插入时，S0 才发起训练读，S2 有效即写回。若 FTQ 已经判定该条件并且只发送有变化的请求，可以由外层 valid 表达写回意图。复用 meta 后无法靠旧快照检测陈旧整项写回；同一起点多次训练在途时，若要求保留中间学到的槽，需要另行仲裁或复核。

## 怎样保证两个槽来自同一个块

设块 A 的 entry 是 `[branch@2, 空]`。块 B 与 A 的 bank、set 和短 tag 相同。B 的 offset 2 是普通指令，offset 8 是 JAL。B 提交时回报 `(B, 8, JAL, T)`。如果训练端凭短 tag 命中便保留旧槽并插入 JAL，就会写出 `[A.branch@2, B.JAL@8]`。即使把预测时的两个完整槽都存进 FTQ，也只能看见 A 的旧槽；这份快照没有验证 B 在 offset 2 的指令。

若要求严格禁止不同起点的槽混合，建议在 FTB 表内按块起点确认归属。对同一地址空间、同一代码版本，以完整 startPC 去掉 bank/set 已使用位后作 tag。训练拍读当前 set，只有有效且完整 tag 匹配才保留旧槽并合并；未命中就选 way，把两个槽都初始化，再填 B 的新分支。不同地址空间可以复用同一虚拟 PC，代码也可能被改写；跨这些情况维持保证还需要相应的上下文区分或失效策略。完整 tag 仅用于训练也可防止混写；预测若仍比短 tag，仍会假命中。当前默认 Sv48 下内部 PC 有 47 位，4 bank 和 128 set 使用 9 位，完整 tag 为 38 位。相对现有 20 位，每项增加 18 位，2048 项共 4.5 KiB 原始存储。

在这个方案里可以让 FTQ 只记本次观察到的、需要 FTB 回查的误预测或预译码修正。对于分支插入和静态目标修正，提交 payload 仍是 `startPC/endOffset/cfiAttribute/target`。要在整机预测正确时也填补主 FTB miss，可额外保留预测时的 `ftbHit`。预测时的槽、目标和 way 均非确认归属的必需字段。

若保留短 tag，也可以从本次预译码的有效指令与执行结果重建整条 entry。这个方案保证写进去的槽来自这次看见的指令，代价是丢掉本次未能验证的旧槽。若还要保留它们，可以把已译码位置的覆盖信息、CFI 类型和直接目标交给训练端，与训练读出的旧槽核对；对未覆盖的位置没有结论。只检查选中的出口成本更低，能纠正本次路径，无法证明另一个槽有效。普通条件分支的 taken 方向和一般 JALR 的动态目标仍需执行结果。

## 可选的逐槽过滤接口

`FTBSlots` 记录预测拍该起点两个槽各自提供的内容。建议直接复用现有槽格式。slot0 保存 `BranchSlot(valid, offset, lower, tarStat)`，隐含 conditional。slot1 保存 `TailSlot(cfiAttribute, offset, lower, tarStat)`，属性为 none 表示空，属性中的 RAS action 区分普通跳转、调用和返回。省去 tag 和 way；训练在真正需要更新时重新查表。FTQ 已保存块起点，比较时用原来的 startPC 和 getTarget 还原目标。tail 为条件分支时取 lower 的低 12 位，JAL 时用 20 位。这样即使当时 TAGE 选了另一个槽，也能验证实际 taken 的那个槽。[槽格式](../../../ansercore/src/frontend/bpu/ftb/FTBBundles.scala) · [目标解码](../../../ansercore/src/frontend/bpu/ftb/FTB.scala)

建议把 `Decoupled[FTBTrain]` 定义为一次**插入或修正请求**。BPU 在提交端结合实际结果和 FTQ 保存的 `meta.ftb` 先过滤。对已提交、实际 taken 的分支，在有效槽中按 endOffset 找到位置，比较类型、RAS action，以及该类型由 FTB 维护的目标。位置缺失或内容有差异才发请求。使用对应槽的 S2 目标可以避免把 TAGE 选择的 fall-through 或 S3 替换过的目标误算为 FTB 的目标错误。

| 字段 | FTQ 来源 | 消费方式 |
| --- | --- | --- |
| `startPC: UInt(PCWidth.W)` | `startAddr` | 标识整条 entry，选 bank、set、tag，同时作为目标压缩的高位基准 |
| `endOffset: UInt(FetchBlockOffsetWidth.W)` | `endOffset` | 在同一块内识别和排序分支。它是指令最后一个半字相对块起点的下标，24 B 配置下合法值为 0 到 11 |
| `cfiAttribute: CFIAttribute` | `cfiAttribute` | 区分条件分支、JAL 和支持的 JALR，tail 保留 RAS action |
| `target: UInt(PCWidth.W)` | taken 时的 `target` | 条件分支和 JAL 用它写入静态目标。JALR 的用途取决于下述后备目标策略。采用前端的半字 PC 单位 |

例如条件分支实际在 offset 5 跳到 T。若 slot0 是 `branch@5 → U` 且 U 与 T 不同，应发修正请求。若 slot0 已存 T，即使 TAGE 猜了不跳，也无需 FTB 训练读。slot1 的 JAL 同时比较属性和静态目标。同一目标上的普通 JAL 与调用也可能需要修正 RAS action。修正可以纠正本次观察到的错误内容，持续的部分 tag 冲突仍可能使两个起点反复覆盖。

对于 JALR，建议学习 tail 的位置、间接类型和 RAS action，使块在此结束。可在分配或类型改变时用可编码的实际目标初始化后备目标，之后同一 JALR 的动态目标变化不触发 FTB 写。当前 S3 若没有 RAS/ITTAGE 覆盖，会沿用 S2 目标。若省略 JALR 目标存储或实际目标超出编码范围，应为后备目标定义有效性及无有效目标时的取址行为。若选择让 FTB 维护最近一次可编码的 JALR 目标，则应将该策略纳入匹配条件，并承担目标变化时的训练流量。[S2/S3 选择](../../../ansercore/src/frontend/bpu/BPU.scala)

## 合并规则

收到请求后，读出 `startPC` 对应的**当前** entry。同位置用实际属性和该类型维护的目标修正，缺位置才插入。把有效槽按 endOffset 从小到大排列，从头开始收录；遇第一条支持的无条件跳转或第二条条件分支即停止。第一条条件分支进 slot0，第二条条件分支或无条件跳转进 slot1。另一笔在途提交可能已经修正该槽，合并结果不变即可免写。表未命中时从空槽开始分配。

| 同一块起点，按发生顺序训练 | slot0 | slot1 | 当两条条件分支均不跳或唯一条件分支不跳 |
| --- | --- | --- | --- |
| 首次在 offset 6 的条件分支 B 跳走 | B@6 | 空 | 顺序取到带宽或页边界 |
| 后来在更早的条件分支 A@2 跳走 | A@2 | B@6 | 下一块从半字 offset 7 开始 |
| 再次在 A@2 跳走 | A@2 | B@6 | 仍从 7 开始。此次没执行到 B，保留 B |
| 又发现条件分支 C@4 taken | A@2 | C@4 | 下一块从 5 开始。B 已落到新边界外 |

直接跳转也服从程序顺序。例如从 `[A@2, B@6]` 合入 `J@4`，得到 `[A@2, J@4]`；在空表首次看到 `J@4` 则得到 `[空, J@4]`。真实 taken 说明某个出口存在，但不说明本次执行到的终点就是这个起点永久的顺序边界。只要 A 还占 slot0，即使方向预测错了，A 本身仍是同一条已知分支。

本方案只在提交过滤后重读，因此可以保留别的在途提交刚学到的槽。当前 RTL 的 `FTBSlots` 已定义为两槽快照，FTB.scala 的输出赋值仍使用旧的 hit/offset 字段，需要接上实际槽内容。若训练读写流水重叠，同一项的后一次更新要看见前一次写回，可以串行处理或旁路。当前 storage 每 bank/way 是单端口，地址由 `Mux1H` 选择。启用训练还需保证同 bank 只放行一个地址请求，并让预测握手与仲裁结果一致。[预测 meta](../../../ansercore/src/frontend/bpu/ftb/FTBBundles.scala) · [storage](../../../ansercore/src/frontend/bpu/ftb/FTBStorage.scala)

## 当前最先要补齐的输入

冷块中间有一条条件分支，S1/S2 顺序预测，执行时才发现它 taken。此时 FTQ 里原先的块尾可能是 offset 11，而真正的分支在 offset 3。现有 SoftBackend redirect 会回传正确位置和执行后的 PC，却把 `redirectNext.cfiAttribute` 固定为全零。FTQ 接受重定向时会用这个字段覆盖块尾属性。于是最需要分配的这条分支，提交时反而可能是 `none`。建议随分支执行结果回传该指令的真实 CFI 属性，并与提交位置对齐；异常或取指刷新不生成分支插入事件。另一个边界是当前 SoftBackend 靠下一 PC 比较检测预测错误，若还要求发现“条件实际 taken 且目标恰等于顺序下一条”的指令，需要直接反馈实际方向。[SoftBackend](../../../ansercore/src/backend/softBackend/softBackend.scala) · [FTQ 写回](../../../ansercore/src/frontend/ftq/FTQ.scala)
