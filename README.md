# Автономный дирижабль

Проект лаборатории робототехники Университета Иннополис: флот дирижаблей в
помещении — своя прошивка полётного контроллера с нуля, P2P-сеть устройств
(blimpnet), симулятор и дашборд флота.

## Структура репозитория

```
.
├── backlog/      # планы, спеки, roadmap, исследования, отчёты сессий
├── firmware/     # прошивка FC, симулятор, ESP-узлы, инструменты
└── README.md
```

## Навигация

- **Задачи и этапы** → [backlog/roadmap.md](backlog/roadmap.md) (треки A–F, вехи
  M1–M4); актуальные статусы — в GitHub Issues (эпики с сабишьюсами) и на
  проект-борде «The Blimp».
- **Архитектура и решения** → [backlog/software-plan.md](backlog/software-plan.md),
  [firmware/docs/architecture.md](firmware/docs/architecture.md), ADR в
  [firmware/docs/adr/](firmware/docs/adr/).
- **Опыт сессий** (ловушки, процедуры стенда, точка остановки) →
  [firmware/docs/handoffs/](firmware/docs/handoffs/).
- **Агентам** → [AGENTS.md](AGENTS.md).

## Сборка и тесты

```bash
cmake -S firmware -B build && cmake --build build
ctest --test-dir build --output-on-failure     # хостовые тесты ядра
./build/sim/blimp_sim --seconds 1              # smoke симулятора
```

Прошивка FC (кросс-сборка, `flash.sh`), ESP-узлы и инструменты флота — в
[firmware/README.md](firmware/README.md) и [firmware/esp/README.md](firmware/esp/README.md).
