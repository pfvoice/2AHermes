#!/usr/bin/env python3
"""2AMate — LLM function-calling tools (智能家居控制)

DeepSeek tools schema + dispatch. 每个 tool 返回中文字符串，
会直接喂回 LLM 生成用户听到的回复。
"""
import json

# 中文模式名 → HA hvac_mode
AC_MODES = {
    '制冷': 'cool', '冷': 'cool',
    '制热': 'heat', '热': 'heat', '暖': 'heat',
    '自动': 'auto',
    '送风': 'fan_only', '风扇': 'fan_only',
    '除湿': 'dry',
}

TOOLS = [
    {
        'type': 'function',
        'function': {
            'name': 'control_light',
            'description': '控制灯的开关和亮度。用户提到开灯/关灯/调亮/调暗时调用。',
            'parameters': {
                'type': 'object',
                'properties': {
                    'action': {
                        'type': 'string',
                        'enum': ['on', 'off', 'toggle'],
                        'description': '开/关/切换',
                    },
                    'room': {
                        'type': 'string',
                        'description': '房间或灯名关键词（如：客厅、卧室），不填则操作唯一的灯',
                    },
                    'brightness': {
                        'type': 'integer',
                        'description': '亮度百分比 1-100，仅调亮度时填',
                    },
                },
                'required': ['action'],
            },
        },
    },
    {
        'type': 'function',
        'function': {
            'name': 'control_ac',
            'description': '控制空调：开关、设温度、设模式（制冷/制热/送风/除湿/自动）。',
            'parameters': {
                'type': 'object',
                'properties': {
                    'action': {
                        'type': 'string',
                        'enum': ['on', 'off', 'set_temp', 'set_mode'],
                        'description': '操作类型',
                    },
                    'room': {
                        'type': 'string',
                        'description': '房间关键词，不填则操作唯一的空调',
                    },
                    'temperature': {
                        'type': 'number',
                        'description': '目标温度（摄氏度），set_temp 时必填',
                    },
                    'mode': {
                        'type': 'string',
                        'description': '模式：制冷/制热/自动/送风/除湿，set_mode 时必填',
                    },
                },
                'required': ['action'],
            },
        },
    },
    {
        'type': 'function',
        'function': {
            'name': 'get_device_state',
            'description': '查询灯或空调的当前状态（开/关、温度、模式）。',
            'parameters': {
                'type': 'object',
                'properties': {
                    'device_type': {
                        'type': 'string',
                        'enum': ['light', 'climate'],
                        'description': 'light=灯, climate=空调',
                    },
                    'room': {
                        'type': 'string',
                        'description': '房间关键词',
                    },
                },
                'required': ['device_type'],
            },
        },
    },
]


def dispatch(ha, name, arguments):
    """执行 tool，返回中文结果字符串。ha: HAClient。"""
    try:
        args = json.loads(arguments) if isinstance(arguments, str) else (arguments or {})
    except Exception:
        return '指令解析失败'

    room = args.get('room') or None
    try:
        if name == 'control_light':
            action = args.get('action', 'toggle')
            brightness = args.get('brightness')
            ent = ha.light(action, room, brightness)
            if action == 'on':
                r = f'{ent["name"]}已打开'
                if brightness is not None:
                    r += f'，亮度调到{brightness}%'
                return r
            if action == 'off':
                return f'{ent["name"]}已关闭'
            return f'{ent["name"]}已切换'

        if name == 'control_ac':
            action = args.get('action', 'on')
            if action == 'on':
                ent = ha.climate('on', room)
                return f'{ent["name"]}已打开'
            if action == 'off':
                ent = ha.climate('off', room)
                return f'{ent["name"]}已关闭'
            if action == 'set_temp':
                t = args.get('temperature')
                if t is None:
                    return '想调到多少度呢？'
                ent = ha.climate('set_temp', room, temperature=t)
                return f'{ent["name"]}温度已设为{t:g}度'
            if action == 'set_mode':
                m = AC_MODES.get(args.get('mode', ''), args.get('mode'))
                if m not in ('cool', 'heat', 'auto', 'fan_only', 'dry'):
                    return '支持的模式：制冷、制热、自动、送风、除湿'
                ent = ha.climate('set_mode', room, mode=m)
                cn = {'cool': '制冷', 'heat': '制热', 'auto': '自动',
                      'fan_only': '送风', 'dry': '除湿'}[m]
                return f'{ent["name"]}已切到{cn}模式'

        if name == 'get_device_state':
            dt = args.get('device_type', 'light')
            domain = 'climate' if dt == 'climate' else 'light'
            ent = ha.resolve_one(domain, room)
            st = ha.get_state(ent['entity_id'])
            state = st.get('state', '未知')
            attrs = st.get('attributes', {})
            if domain == 'climate':
                cur = attrs.get('current_temperature', '?')
                tgt = attrs.get('temperature', '?')
                return f'{ent["name"]}：{state}，当前{cur}度，目标{tgt}度'
            return f'{ent["name"]}：{"开着" if state == "on" else "关着"}'

        return f'未知指令：{name}'
    except Exception as e:
        return str(e)
