# JSON protocol baseline fixtures

These files record what master's encoder sends, captured on Java 8. `JsonProtocolFixtures.samples()` defines the inputs, with fixed message IDs, envelope IDs, dates and timestamps; each sample's name is its file name. Test-only message class names are part of the fixtures.

- The first 11 files were captured from master `d16f8455`.
- `nested-pojo`, `contains-agent-request` and `agent-for-service-response` were captured from master `d3f91d6b`. Nothing in the codec changed between the two commits, and the first 11 files are byte-identical on both.
- `parameter-response-no-readonly` is an input, not encoder output. It is what fjagepy sends for a `ParameterRsp`, which has no `readonly` field.

`JsonProtocolCompatibilityTest` compares the encoder's output with these files. It checks member order exactly for typed messages, and sorts object members where map iteration order isn't part of the contract. The sorted comparison keeps numbers as they are spelled. Separate checks cover escaped strings (HTML characters such as `<` and `=` are written as themselves; quotes, backslashes and control characters are escaped), Base64 data, `clazz` before `data` in every wrapper, and signed zero. Decoding checks cover headers, typed values, every primitive array type, and parameter requests and responses.

The non-finite fixtures contain bare `NaN` and `Infinity` tokens. These are not standard JSON, but they are what master sends, and Gson's lenient parser reads them. Don't reformat these files with a strict JSON tool.

Some baselines record behavior that later changes alter. The new output is under `corrected/`, as listed below.

## Approved differences

Never regenerate the baseline files with a changed encoder. When a change is approved to alter the output, add the expected output under `corrected/`, using the baseline's file name. The test uses the `corrected/` file in place of the baseline. List each approved difference below.

- Null fields inside a message are always written, and the envelope never writes them. `nested-message` and `nested-pojo` gain the null fields that followed the nested message (`after`, and `a` inside `pojo`). `contains-agent-request` and `agent-for-service-response` lose `"message":null`.
- `GenericMessage` writes `sentAt` after `sender`, as typed messages do. `generic-message`, `generic-nonfinite` and `legacy-enum` gain `"sentAt":1700000000456`.
- `typed-message` and `generic-message`: `<`, `>`, `&`, `=` and `'` are written as themselves instead of `\u003c`, `\u003e`, `\u0026`, `\u003d` and `\u0027`, since HTML escaping is turned off.

## Running

`./gradlew test --tests 'org.arl.fjage.remote.JsonProtocolCompatibilityTest' -x buildjs -x setupPyVenv --no-daemon`

The benchmark, `JsonCodecBenchmark`, is a manual harness that JUnit doesn't run. It prints one CSV row per case: nanoseconds per operation, bytes allocated per operation, and the iteration count. `--include=REGEX` picks cases and `--scale=N` scales the iteration counts.

The baseline numbers were measured on Java 8 with only fjage's classes, Gson and Groovy on the classpath. Run `./gradlew compileTestJava` first, then:

`java -cp build/classes/java/main:build/classes/java/test:<gson-2.14.0.jar>:<groovy-2.5.23.jar> org.arl.fjage.remote.JsonCodecBenchmark`

A class lookup that misses goes through `GroovyClassLoader`, which searches every classpath entry, so `known-enums64`, `unknown-qualified-parameter` and `unknown-message-class` get slower on a larger classpath. On the full test runtime classpath they take about three times as long and allocate three to four times as much. Compare numbers only between runs on the same classpath.
