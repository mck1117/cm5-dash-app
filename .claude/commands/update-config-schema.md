---
description: Update config.schema.json when any json config field is added, removed, or changed in the C++ source.
---

# Update Config Schema

When you add, remove, or change any field that raydash reads from `config.json`, you **must** update `config.schema.json` to match.

## When this applies

- Adding a new provider type to `reload()` in `main.cpp` or `replay.cpp`
- Adding a new config field to any provider constructor (CAN, CSV, gpsd, lm-sensors)
- Adding a new gauge type in `page.cpp`
- Adding a new top-level config key anywhere
- Adding a new `pager` mode
- Changing a default value
- Adding or removing a field from `lap_timer`, `log`, `racecapture`, or `overlay`

## How to update the schema

1. **Find the parsing code** — search for the field name with `value(` or `at(` in the source file where the change was made.
2. **Identify the schema location** — `config.schema.json` mirrors the JSON structure. Navigate to the matching `properties` block.
3. **Apply the change:**
   - New field → add a property entry with `type`, `description`, and `default` (if optional).
   - Removed field → delete the property entry.
   - New enum value → add it to the `enum` array.
   - Changed default → update the `default` value.
   - New required field → add it to the `required` array of its parent object.
4. **Verify** the schema is still valid JSON (`python3 -m json.tool config.schema.json`).

## Schema location

`config.schema.json` at the repo root.

Users get IDE autocompletion and inline validation by adding this line to their config:
```json
"$schema": "./config.schema.json"
```
