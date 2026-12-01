# Future Product Memo

> 状态：历史参考；不作为现行合同，当前入口见 [维护索引](../system/esp32_demo_release_maintenance.md)（2026-12-01 文档整理补标，依据文档自述与最后修改日期；未逐条对照源码）

Task-Demo-Align reinforces one planning rule: the engineering demo should stay aligned with firmware semantics and SDK capability, but product strategy remains elsewhere.

Implications:

- future auto-adjust / manual override UX should continue to live in product-side app layers
- future attribution UX should continue to live in product-side app layers
- the demo may show lightweight debug mirrors of those states only when a clean, already-available adapter exists
- no future task should treat CH341 as the default path for new SonicWave protocol capability
