#!/usr/bin/env python3
"""2AMate — Home Assistant connector

Pure-stdlib REST client for Home Assistant. Provides:
  - entity discovery with Chinese friendly-name fuzzy match
  - light / climate (空调) control helpers
  - state query

HA token: Profile → Long-lived access tokens.
"""
import json
import time
import urllib.request
import urllib.error


class HAError(Exception):
    pass


class HAClient:
    def __init__(self, base_url, token, timeout=8):
        self.base_url = base_url.rstrip('/')
        self.token = token
        self.timeout = timeout
        self._states_cache = None
        self._states_ts = 0.0

    # ---------- low level ----------
    def _req(self, method, path, payload=None):
        url = self.base_url + path
        data = json.dumps(payload).encode() if payload is not None else None
        req = urllib.request.Request(url, data=data, method=method)
        req.add_header('Authorization', f'Bearer {self.token}')
        req.add_header('Content-Type', 'application/json')
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                body = resp.read()
                return json.loads(body) if body else {}
        except urllib.error.HTTPError as e:
            raise HAError(f'HTTP {e.code}: {e.read()[:200]!r}')
        except Exception as e:
            raise HAError(str(e))

    # ---------- states ----------
    def get_states(self, max_age=5.0):
        """All entity states, cached max_age seconds."""
        now = time.time()
        if self._states_cache is None or now - self._states_ts > max_age:
            self._states_cache = self._req('GET', '/api/states')
            self._states_ts = now
        return self._states_cache

    def get_state(self, entity_id):
        return self._req('GET', f'/api/states/{entity_id}')

    # ---------- entity discovery ----------
    def find_entities(self, domain=None, keyword=None):
        """Fuzzy match by friendly_name / entity_id. keyword 支持中文如 '客厅'."""
        out = []
        for st in self.get_states():
            eid = st.get('entity_id', '')
            if domain and not eid.startswith(domain + '.'):
                continue
            name = st.get('attributes', {}).get('friendly_name', '')
            if keyword and keyword not in name and keyword not in eid:
                continue
            out.append({'entity_id': eid, 'name': name, 'state': st.get('state')})
        return out

    def resolve_one(self, domain, keyword=None):
        """Resolve to a single entity_id. Raises HAError if 0 or >1."""
        matches = self.find_entities(domain, keyword)
        if not matches:
            raise HAError(f'找不到设备：{domain} {keyword or ""}'.strip())
        if len(matches) > 1:
            names = '、'.join(m['name'] for m in matches[:6])
            raise HAError(f'匹配到多个设备（{names}），请说得更具体')
        return matches[0]

    # ---------- services ----------
    def call_service(self, domain, service, entity_id, **data):
        payload = {'entity_id': entity_id}
        payload.update(data)
        return self._req('POST', f'/api/services/{domain}/{service}', payload)

    # ---------- light ----------
    def light(self, action, keyword=None, brightness=None):
        """action: on/off/toggle. brightness: 0-100 (百分比)."""
        ent = self.resolve_one('light', keyword)
        if action == 'toggle':
            self.call_service('light', 'toggle', ent['entity_id'])
        elif action == 'on':
            extra = {}
            if brightness is not None:
                extra['brightness_pct'] = max(1, min(100, int(brightness)))
            self.call_service('light', 'turn_on', ent['entity_id'], **extra)
        elif action == 'off':
            self.call_service('light', 'turn_off', ent['entity_id'])
        else:
            raise HAError(f'未知灯操作：{action}')
        return ent

    # ---------- climate (空调) ----------
    def climate(self, action, keyword=None, temperature=None, mode=None):
        """action: on/off/set_temp/set_mode. mode: cool/heat/auto/fan_only/dry."""
        ent = self.resolve_one('climate', keyword)
        eid = ent['entity_id']
        if action == 'on':
            self.call_service('climate', 'turn_on', eid)
        elif action == 'off':
            self.call_service('climate', 'turn_off', eid)
        elif action == 'set_temp':
            if temperature is None:
                raise HAError('缺少温度')
            self.call_service('climate', 'set_temperature', eid,
                              temperature=float(temperature))
        elif action == 'set_mode':
            if not mode:
                raise HAError('缺少模式')
            self.call_service('climate', 'set_hvac_mode', eid, hvac_mode=mode)
        else:
            raise HAError(f'未知空调操作：{action}')
        return ent

    # ---------- summary for brain prompt ----------
    def devices_summary(self):
        """Compact device list for LLM system prompt grounding."""
        lines = []
        for domain, label in (('light', '灯'), ('climate', '空调')):
            for e in self.find_entities(domain):
                lines.append(f"- {e['name']}（{label}，当前：{e['state']}）")
        return '\n'.join(lines) if lines else '（未发现可控设备）'


if __name__ == '__main__':
    import sys
    # 手测: python3 ha_connector.py http://HA:8123 TOKEN [keyword]
    cli = HAClient(sys.argv[1], sys.argv[2])
    kw = sys.argv[3] if len(sys.argv) > 3 else None
    print(json.dumps(cli.find_entities(keyword=kw), ensure_ascii=False, indent=1))
