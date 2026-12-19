"""EHEIM professionel 5e pump controller (experimental, see README.md)."""

import esphome.codegen as cg
from esphome.components import (
    binary_sensor,
    button,
    datetime,
    logger,
    number,
    select,
    sensor,
    text_sensor,
    time as time_,
    uart,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_NAME,
    CONF_TIME_ID,
    DEVICE_CLASS_CONNECTIVITY,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_FREQUENCY,
    DEVICE_CLASS_PROBLEM,
    DEVICE_CLASS_RUNNING,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_PERCENT,
    UNIT_HERTZ,
    UNIT_HOUR,
    UNIT_SECOND,
)

DEPENDENCIES = ["uart"]
AUTO_LOAD = [
    "binary_sensor",
    "button",
    "datetime",
    "number",
    "select",
    "sensor",
    "text_sensor",
]

CONF_CLEANING_DONE = "cleaning_done"
CONF_CONTROLS = "controls"
CONF_DEBUG_SERIAL = "debug_serial"
CONF_LOW_FLOW_DELAY = "low_flow_delay"
CONF_LOW_FLOW_RATIO = "low_flow_ratio"
CONF_START_PUMP = "start_pump"
UNIT_LITRE_PER_HOUR = "L/h"

ns = cg.esphome_ns.namespace("eheim_5e")
Eheim5e = ns.class_("Eheim5e", cg.PollingComponent, uart.UARTDevice)
SettingSelect = ns.class_("SettingSelect", select.Select)
SettingNumber = ns.class_("SettingNumber", number.Number)
SettingTime = ns.class_("SettingTime", datetime.TimeEntity)
KeyButton = ns.class_("KeyButton", button.Button)
CleanedButton = ns.class_("CleanedButton", button.Button)
Setting = cg.global_ns.namespace("eheim_protocol").enum("Setting")

# l/h per step 0..14, same table as FLOW_2078 in eheim_protocol.h
FLOW_2078 = [400, 470, 540, 600, 650, 700, 745, 785, 825, 865, 905, 945, 985, 1025, 1065]


def _flow():
    return sensor.sensor_schema(
        unit_of_measurement=UNIT_LITRE_PER_HOUR,
        accuracy_decimals=0,
        device_class="volume_flow_rate",
        state_class=STATE_CLASS_MEASUREMENT,
    )


def _frequency():
    return sensor.sensor_schema(
        unit_of_measurement=UNIT_HERTZ,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_FREQUENCY,
        state_class=STATE_CLASS_MEASUREMENT,
    )


def _hours():
    return sensor.sensor_schema(
        unit_of_measurement=UNIT_HOUR,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DURATION,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    )


def _raw():
    return sensor.sensor_schema(
        accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    )


SENSORS = {
    "flow": _flow(),
    "flow_target": _flow(),
    "frequency": _frequency(),
    "frequency_target": _frequency(),
    "current_raw": _raw(),
    "mode_raw": _raw(),
    "run_time": _hours(),
    # The pump's own field. On the filter tested it stays at 4320 (6 months), so it isn't a countdown.
    "service_remaining": _hours(),
    # Filter condition from flow per Hz, see eheim_health.h
    "control_reserve": sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
        icon="mdi:gauge",
    ),
    # Frequency a clean filter needs for the current target (learned per step)
    "clean_frequency": sensor.sensor_schema(
        unit_of_measurement=UNIT_HERTZ,
        accuracy_decimals=1,
        device_class=DEVICE_CLASS_FREQUENCY,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
}
BINARY_SENSORS = {
    "connected": binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_CONNECTIVITY,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    "running": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_RUNNING),
    "low_flow": binary_sensor.binary_sensor_schema(device_class=DEVICE_CLASS_PROBLEM),
    "cleaning_needed": binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_PROBLEM, icon="mdi:air-filter"
    ),
    "gas_suspected": binary_sensor.binary_sensor_schema(
        device_class=DEVICE_CLASS_PROBLEM, icon="mdi:chart-bubble"
    ),
}
TEXT_SENSORS = {
    "error": text_sensor.text_sensor_schema(),
    "pump_type": text_sensor.text_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
    "pump_firmware": text_sensor.text_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    ),
}


# key: (setting, German default name, options or None for the flow table)
MODES = ["Konstant", "Bio", "Puls", "Manuell"]
FLOW_OPTIONS = [f"{flow} {UNIT_LITRE_PER_HOUR}" for flow in FLOW_2078]
SELECTS = {
    "mode": (Setting.SET_MODE, "Modus", MODES),
    "constant_flow": (Setting.SET_CONSTANT_FLOW, "Konstant Durchfluss", FLOW_OPTIONS),
    "day_flow": (Setting.SET_DAY_FLOW, "Bio Durchfluss Tag", FLOW_OPTIONS),
    "night_flow": (Setting.SET_NIGHT_FLOW, "Bio Durchfluss Nacht", FLOW_OPTIONS),
    "pulse_high_flow": (Setting.SET_PULSE_HIGH_FLOW, "Puls Durchfluss hoch", FLOW_OPTIONS),
    "pulse_low_flow": (Setting.SET_PULSE_LOW_FLOW, "Puls Durchfluss niedrig", FLOW_OPTIONS),
    "min_flow": (Setting.SET_MIN_FLOW, "Durchfluss Minimum", FLOW_OPTIONS),
    "max_flow": (Setting.SET_MAX_FLOW, "Durchfluss Maximum", FLOW_OPTIONS),
}
NUMBERS = {
    "pulse_high_time": (Setting.SET_PULSE_HIGH_TIME, "Puls Dauer hoch"),
    "pulse_low_time": (Setting.SET_PULSE_LOW_TIME, "Puls Dauer niedrig"),
}
TIMES = {
    "day_start": (Setting.SET_DAY_START, "Bio Tagesbeginn"),
    "night_start": (Setting.SET_NIGHT_START, "Bio Nachtbeginn"),
}
BUTTONS = {"manual_up": (0x02, "Manuell mehr"), "manual_down": (0x04, "Manuell weniger")}


def _controls(schemas):
    return {
        cv.Optional(key, default={CONF_NAME: name}): schema
        for key, name, schema in schemas
    }


# Without this block no command code is compiled in and the firmware can only read.
CONTROLS_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TIME_ID): cv.use_id(time_.RealTimeClock),
        **_controls(
            (
                key,
                name,
                select.select_schema(SettingSelect)
                if key == "mode"
                else select.select_schema(
                    SettingSelect, entity_category=ENTITY_CATEGORY_CONFIG
                ),
            )
            for key, (_, name, _) in SELECTS.items()
        ),
        **_controls(
            (
                key,
                name,
                number.number_schema(
                    SettingNumber,
                    unit_of_measurement=UNIT_SECOND,
                    entity_category=ENTITY_CATEGORY_CONFIG,
                ),
            )
            for key, (_, name) in NUMBERS.items()
        ),
        **_controls(
            (key, name, datetime.time_schema(SettingTime))
            for key, (_, name) in TIMES.items()
        ),
        **_controls(
            (key, name, button.button_schema(KeyButton))
            for key, (_, name) in BUTTONS.items()
        ),
    }
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(Eheim5e),
            cv.Optional(CONF_LOW_FLOW_RATIO, default=0.7): cv.percentage,
            cv.Optional(
                CONF_LOW_FLOW_DELAY, default="10min"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_CONTROLS): CONTROLS_SCHEMA,
            cv.Optional(CONF_CLEANING_DONE): button.button_schema(
                CleanedButton, icon="mdi:broom"
            ),
            # Like stock: send "pump on" at start and whenever the pump reports that it is off
            cv.Optional(CONF_START_PUMP, default=True): cv.boolean,
            # Bench board only: mixes the log into the pump line
            cv.Optional(CONF_DEBUG_SERIAL, default=False): cv.boolean,
            **{cv.Optional(k): v for k, v in SENSORS.items()},
            **{cv.Optional(k): v for k, v in BINARY_SENSORS.items()},
            **{cv.Optional(k): v for k, v in TEXT_SENSORS.items()},
        }
    )
    .extend(cv.polling_component_schema("5s"))
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "eheim_5e",
    baud_rate=115200,
    require_tx=True,
    require_rx=True,
    data_bits=8,
    parity="NONE",
    stop_bits=1,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)

    cg.add(var.set_low_flow_ratio(config[CONF_LOW_FLOW_RATIO]))
    cg.add(var.set_low_flow_delay(config[CONF_LOW_FLOW_DELAY]))

    for group, factory, kind in (
        (SENSORS, sensor.new_sensor, "sensor"),
        (BINARY_SENSORS, binary_sensor.new_binary_sensor, "binary_sensor"),
        (TEXT_SENSORS, text_sensor.new_text_sensor, "text_sensor"),
    ):
        for key in group:
            if key in config:
                entity = await factory(config[key])
                cg.add(getattr(var, f"set_{key}_{kind}")(entity))

    cg.add(var.set_start_pump(config[CONF_START_PUMP]))
    if cleaned := config.get(CONF_CLEANING_DONE):
        entity = await button.new_button(cleaned)
        await cg.register_parented(entity, var)
    if config[CONF_DEBUG_SERIAL]:
        cg.add_define("USE_EHEIM_5E_DEBUG_SERIAL")
        logger.request_log_listener()

    if controls := config.get(CONF_CONTROLS):
        await _controls_to_code(var, controls)


async def _controls_to_code(var, config):
    cg.add_define("USE_EHEIM_5E_CONTROLS")
    cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))
    for key, (setting, _, options) in SELECTS.items():
        entity = await select.new_select(config[key], setting, options=options)
        await cg.register_parented(entity, var)
        cg.add(var.register_select(setting, entity))
    for key, (setting, _) in NUMBERS.items():
        entity = await number.new_number(
            config[key], setting, min_value=10, max_value=300, step=5
        )
        await cg.register_parented(entity, var)
        cg.add(var.register_number(setting, entity))
    for key, (setting, _) in TIMES.items():
        entity = await datetime.new_datetime(config[key], setting)
        await cg.register_parented(entity, var)
        cg.add(var.register_time(setting, entity))
    for key, (code, _) in BUTTONS.items():
        entity = await button.new_button(config[key], code)
        await cg.register_parented(entity, var)
