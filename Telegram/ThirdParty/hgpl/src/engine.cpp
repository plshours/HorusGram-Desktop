// C++20, hgpl/src/engine.cpp, hardened Duktape-hosted JS plugin runtime (memory cap, exec timeout, stripped globals).
#include "hgpl/engine.h"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

#include "duktape.h"
#include "hgpl/host.h"

namespace hgpl {

struct SandboxGuard {
    std::size_t allocated_bytes = 0;
    std::size_t max_memory_bytes = 16u * 1024u * 1024u;
    bool timeout_active = false;
    std::chrono::steady_clock::time_point deadline{};
    bool timed_out = false;
    bool oom_hit = false;
};

struct JsEngineBridge {
    JsEngine* engine = nullptr;
    std::string plugin_id;
    int next_callback = 0;
    std::size_t max_callbacks = 512;
};

} // namespace hgpl

extern "C" int hgpl_duk_exec_timeout_check(void* udata) {
    auto* guard = static_cast<hgpl::SandboxGuard*>(udata);
    if (!guard || !guard->timeout_active) return 0;
    if (std::chrono::steady_clock::now() >= guard->deadline) {
        guard->timed_out = true;
        return 1;
    }
    return 0;
}

namespace hgpl {
namespace {

using Bridge = JsEngineBridge;

struct alignas(std::max_align_t) AllocHeader {
    std::size_t size;
};

void* sandbox_alloc(void* udata, duk_size_t size) {
    auto* guard = static_cast<SandboxGuard*>(udata);
    if (size == 0) return nullptr;
    if (size > std::numeric_limits<std::size_t>::max() - sizeof(AllocHeader)) {
        if (guard) guard->oom_hit = true;
        return nullptr;
    }
    if (guard && (guard->allocated_bytes + size > guard->max_memory_bytes)) {
        guard->oom_hit = true;
        return nullptr;
    }
    auto* raw = static_cast<AllocHeader*>(std::malloc(sizeof(AllocHeader) + size));
    if (!raw) return nullptr;
    raw->size = size;
    if (guard) guard->allocated_bytes += size;
    return raw + 1;
}

void* sandbox_realloc(void* udata, void* ptr, duk_size_t size) {
    auto* guard = static_cast<SandboxGuard*>(udata);
    if (!ptr) return sandbox_alloc(udata, size);
    auto* old_header = static_cast<AllocHeader*>(ptr) - 1;
    const std::size_t old_size = old_header->size;
    if (size == 0) {
        if (guard && guard->allocated_bytes >= old_size) {
            guard->allocated_bytes -= old_size;
        }
        std::free(old_header);
        return nullptr;
    }
    if (size > std::numeric_limits<std::size_t>::max() - sizeof(AllocHeader)) {
        if (guard) guard->oom_hit = true;
        return nullptr;
    }
    if (guard && size > old_size) {
        const std::size_t delta = size - old_size;
        if (guard->allocated_bytes + delta > guard->max_memory_bytes) {
            guard->oom_hit = true;
            return nullptr;
        }
    }
    auto* next = static_cast<AllocHeader*>(std::realloc(old_header, sizeof(AllocHeader) + size));
    if (!next) return nullptr;
    next->size = size;
    if (guard) {
        if (size >= old_size) guard->allocated_bytes += (size - old_size);
        else if (guard->allocated_bytes >= (old_size - size)) guard->allocated_bytes -= (old_size - size);
    }
    return next + 1;
}

void sandbox_free(void* udata, void* ptr) {
    if (!ptr) return;
    auto* guard = static_cast<SandboxGuard*>(udata);
    auto* header = static_cast<AllocHeader*>(ptr) - 1;
    if (guard && guard->allocated_bytes >= header->size) {
        guard->allocated_bytes -= header->size;
    }
    std::free(header);
}

struct TimeoutScope {
    SandboxGuard* guard;
    bool prev_active = false;
    std::chrono::steady_clock::time_point prev_deadline{};

    TimeoutScope(SandboxGuard* g, int timeout_ms) : guard(g) {
        if (guard && timeout_ms > 0) {
            prev_active = guard->timeout_active;
            prev_deadline = guard->deadline;
            guard->timed_out = false;
            guard->timeout_active = true;
            guard->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        }
    }

    ~TimeoutScope() {
        if (guard) {
            guard->timeout_active = prev_active;
            guard->deadline = prev_deadline;
        }
    }
};

// Facade handed to every plugin. Captures raw native bridges inside an IIFE closure,
// removes them from the global object, strips Duktape/eval/Function, and freezes hg.
constexpr const char* kPrelude = R"JS(
var hg = (function (global) {
  var _log = global.__hg_log;
  var _setting_get = global.__hg_setting_get;
  var _setting_set = global.__hg_setting_set;
  var _settings_all = global.__hg_settings_all;
  var _settings_import = global.__hg_settings_import;
  var _hook_add = global.__hg_hook_add;
  var _hook_remove = global.__hg_hook_remove;
  var _menu_add = global.__hg_menu_add;
  var _menu_remove = global.__hg_menu_remove;
  var _send_message = global.__hg_send_message;
  var _request = global.__hg_request;
  var _assets_list = global.__hg_assets_list;
  var _asset_read = global.__hg_asset_read;
  var _toast = global.__hg_toast;
  var _alert = global.__hg_alert;
  var _active_account = global.__hg_active_account;
  var _locale = global.__hg_locale;
  var _run_on_queue = global.__hg_run_on_queue;
  var _meta = global.__hg_meta;
  var _sdk_version = global.__hg_sdk_version;
  var _cb = global.__hg_cb;
  var _set_def = global.__hg_set_def;

  // Strip raw native bridges and dangerous engine internals from the global scope.
  var _remove = [
    '__hg_log', '__hg_setting_get', '__hg_setting_set', '__hg_settings_all',
    '__hg_settings_import', '__hg_hook_add', '__hg_hook_remove', '__hg_menu_add',
    '__hg_menu_remove', '__hg_send_message', '__hg_request', '__hg_assets_list',
    '__hg_asset_read', '__hg_toast', '__hg_alert', '__hg_active_account',
    '__hg_locale', '__hg_run_on_queue', '__hg_meta', '__hg_sdk_version',
    '__hg_cb', '__hg_set_def', 'Duktape', 'eval'
  ];
  for (var ri = 0; ri < _remove.length; ri++) {
    try { delete global[_remove[ri]]; } catch (e) {}
  }

  function __hg_one(object, snake, camel) {
    if (!object) return undefined;
    if (object[snake] !== undefined) return object[snake];
    if (camel !== undefined && object[camel] !== undefined) return object[camel];
    return undefined;
  }

  function __hg_text(value, fallback) {
    return value === undefined || value === null ? (fallback === undefined ? '' : fallback) : String(value);
  }

  function __hg_flag(object, snake, camel) {
    return !!__hg_one(object, snake, camel);
  }

  var api = {};
  api.meta = Object.freeze(JSON.parse(_meta()));
  api.plugin_id = api.meta.id || '';
  api.version = _sdk_version();
  api.json = Object.freeze({
    encode: function (value) { return JSON.stringify(value); },
    decode: function (text) { return JSON.parse(text); }
  });

  api.HookStrategy = Object.freeze({ DEFAULT: 'DEFAULT', CANCEL: 'CANCEL', MODIFY: 'MODIFY', MODIFY_FINAL: 'MODIFY_FINAL' });
  api.AppEvent = Object.freeze({ START: 'app_start', STOP: 'app_stop', PAUSE: 'app_pause', RESUME: 'app_resume' });
  api.MenuType = Object.freeze({
    MESSAGE_CONTEXT_MENU: 'message_context_menu',
    DRAWER_MENU: 'drawer_menu',
    MAIN_MENU: 'main_menu',
    CHAT_ACTION_MENU: 'chat_action_menu',
    PROFILE_ACTION_MENU: 'profile_action_menu'
  });

  function __hg_log_args(level, args) {
    var text = __hg_text(args[0], '');
    var index = 1;
    text = text.replace(/%[sdij%]/g, function (token) {
      if (token === '%%') return '%';
      if (index >= args.length) return token;
      var value = args[index++];
      if (token === '%d' || token === '%i') return String(parseInt(value, 10));
      if (token === '%j') return api.json.encode(value);
      return __hg_text(value);
    });
    _log(level, text);
  }

  api.log = Object.freeze({
    debug: function () { __hg_log_args(0, arguments); },
    info: function () { __hg_log_args(1, arguments); },
    warn: function () { __hg_log_args(2, arguments); },
    error: function () { __hg_log_args(3, arguments); },
    exception: function () { __hg_log_args(3, arguments); },
    dump: function (value) { _log(1, api.json.encode(value)); }
  });

  api.settings = Object.freeze({
    get: function (key, fallback) {
      var raw = _setting_get(String(key), JSON.stringify(fallback === undefined ? null : fallback));
      var value = JSON.parse(raw);
      if (value === null && fallback !== undefined) return fallback;
      return value;
    },
    set: function (key, value) {
      _setting_set(String(key), JSON.stringify(value === undefined ? null : value));
    },
    all: function () { return JSON.parse(_settings_all()); },
    import: function (values) { _settings_import(JSON.stringify(values || {})); }
  });

  api.hooks = Object.freeze({
    add: function (event, options) {
      options = options || {};
      var name = String(event);
      var substring = __hg_flag(options, 'match_substring', 'matchSubstring') || __hg_flag(options, 'substring');
      var priority = parseInt(__hg_one(options, 'priority'), 10) || 0;
      _hook_add(0, name, substring, priority);
      _hook_add(1, name, substring, priority);
      _hook_add(2, name, substring, priority);
      _hook_add(3, name, substring, priority);
      return true;
    },
    remove: function (event, options) {
      options = options || {};
      var substring = __hg_flag(options, 'match_substring', 'matchSubstring') || __hg_flag(options, 'substring');
      _hook_remove(String(event), substring);
      return true;
    },
    addSendMessage: function (priority) {
      _hook_add(4, '', false, parseInt(priority, 10) || 0);
      return true;
    }
  });

  api.menu = Object.freeze({
    add: function (descriptor) {
      var source = descriptor || {};
      var copy = {
        item_id: __hg_text(__hg_one(source, 'item_id', 'itemId')),
        menu_type: __hg_text(__hg_one(source, 'menu_type', 'menuType'), 'message_context_menu'),
        text: __hg_text(source.text),
        subtext: __hg_text(source.subtext),
        icon: __hg_text(source.icon),
        condition: __hg_text(source.condition),
        priority: parseInt(source.priority, 10) || 0,
        callback: -1
      };
      var click = __hg_one(source, 'on_click', 'onClick');
      if (typeof click === 'function') copy.callback = _cb(click);
      return _menu_add(JSON.stringify(copy));
    },
    remove: function (item_id) { return _menu_remove(String(item_id)); }
  });

  api.MenuItemData = function (options) { return options || {}; };

  var clientFn = function (account) {
    var index = (account === undefined || account === null) ? _active_account() : (account | 0);
    var acc = {
      account: index,
      sendMessage: function (params) { return _send_message(index, JSON.stringify(params || {})); },
      request: function (name, payload) { return JSON.parse(_request(index, String(name), JSON.stringify(payload || {}))); },
      activeAccount: function () { return _active_account(); },
      runOnQueue: function (fn) {
        if (typeof fn !== 'function') return false;
        var id = _cb(fn);
        if (id < 0) return false;
        _run_on_queue(id);
        return true;
      }
    };
    acc.send_message = acc.sendMessage;
    acc.run_on_queue = acc.runOnQueue;
    acc.active_account = acc.activeAccount;
    return Object.freeze(acc);
  };
  clientFn.sendMessage = function (account, params) {
    return _send_message(account | 0, JSON.stringify(params || {}));
  };
  clientFn.request = function (account, name, payload) {
    return JSON.parse(_request(account | 0, String(name), JSON.stringify(payload || {})));
  };
  clientFn.activeAccount = function () { return _active_account(); };
  clientFn.runOnQueue = function (fn) {
    if (typeof fn !== 'function') return false;
    var id = _cb(fn);
    if (id < 0) return false;
    _run_on_queue(id);
    return true;
  };
  api.client = Object.freeze(clientFn);

  api.assets = Object.freeze({
    list: function () { return JSON.parse(_assets_list()); },
    exists: function (name) { return _asset_read(String(name)) !== null; },
    read: function (name) {
      var text = _asset_read(String(name));
      return text === null ? null : text;
    },
    readJson: function (name) {
      var text = _asset_read(String(name));
      return text === null ? null : JSON.parse(text);
    }
  });

  var __hg_string_tables = {};
  api.strings = Object.freeze({
    add: function (locale, table) {
      var key = __hg_text(locale, 'en');
      var target = __hg_string_tables[key] || (__hg_string_tables[key] = {});
      for (var name in table) {
        if (Object.prototype.hasOwnProperty.call(table, name)) target[name] = table[name];
      }
      return api.strings;
    },
    get: function (key, fallback) {
      var order = [_locale(), 'en', '*'];
      for (var i = 0; i < order.length; i++) {
        var table = __hg_string_tables[order[i]];
        if (table && table[key] !== undefined) return table[key];
      }
      return fallback === undefined ? key : fallback;
    },
    locale: function () { return _locale(); }
  });

  api.ui = Object.freeze({
    base: function (type, options) {
      var o = options || {};
      var d = {
        type: type,
        key: __hg_text(o.key),
        text: __hg_text(o.text),
        subtext: __hg_text(o.subtext),
        icon: __hg_text(o.icon),
        hint: __hg_text(o.hint),
        link_alias: __hg_text(__hg_one(o, 'link_alias', 'linkAlias')),
        mask: __hg_text(o.mask),
        default: o.default,
        items: o.items,
        accent: __hg_flag(o, 'accent'),
        red: __hg_flag(o, 'red'),
        multiline: __hg_flag(o, 'multiline'),
        max_length: parseInt(__hg_one(o, 'max_length', 'maxLength'), 10) || 0,
        callback: -1,
        long_click: -1,
        sub_page: -1,
        factory: -1
      };
      var change = __hg_one(o, 'on_change', 'onChange');
      var click = __hg_one(o, 'on_click', 'onClick');
      var longClick = __hg_one(o, 'on_long_click', 'onLongClick');
      var subPage = __hg_one(o, 'create_sub_fragment', 'createSubFragment');
      if (typeof change === 'function') d.callback = _cb(change);
      if (typeof click === 'function') d.callback = _cb(click);
      if (typeof longClick === 'function') d.long_click = _cb(longClick);
      if (typeof subPage === 'function') d.sub_page = _cb(subPage);
      if (typeof o.factory === 'function') d.factory = _cb(o.factory);
      else if (o.factory !== undefined) d.factory = -2;
      if (o.view !== undefined) d.view = o.view;
      else if (o.item !== undefined) d.view = o.item;
      else if (o.factory_args !== undefined) d.view = o.factory_args;
      return d;
    },
    Header: function (o) { return api.ui.base('header', o); },
    Divider: function (o) { return api.ui.base('divider', o); },
    Switch: function (o) { return api.ui.base('switch', o); },
    Selector: function (o) { return api.ui.base('selector', o); },
    Input: function (o) { return api.ui.base('input', o); },
    Text: function (o) { return api.ui.base('text', o); },
    EditText: function (o) { return api.ui.base('edit_text', o); },
    Custom: function (o) { return api.ui.base('custom', o); },
    toast: function (text) { _toast(__hg_text(text)); },
    bulletin: function (text) { _toast(__hg_text(text)); },
    alert: function (title, text) { _alert(__hg_text(title), __hg_text(text)); }
  });

  api.HookResult = function (options) {
    var source = options || {};
    var result = { strategy: source.strategy || 'DEFAULT' };
    if (source.request !== undefined) result.request = source.request;
    if (source.response !== undefined) result.response = source.response;
    if (source.update !== undefined) result.update = source.update;
    if (source.updates !== undefined) result.updates = source.updates;
    if (source.params !== undefined) result.params = source.params;
    return result;
  };

  api.define = function (definition) {
    var def = definition || {};
    var aliases = [
      ['onLoad', 'on_plugin_load'],
      ['onUnload', 'on_plugin_unload'],
      ['onAppEvent', 'on_app_event'],
      ['preRequestHook', 'pre_request_hook'],
      ['postRequestHook', 'post_request_hook'],
      ['onUpdateHook', 'on_update_hook'],
      ['onUpdatesHook', 'on_updates_hook'],
      ['onSendMessageHook', 'on_send_message_hook'],
      ['createSettings', 'create_settings']
    ];
    for (var i = 0; i < aliases.length; i++) {
      if (typeof def[aliases[i][0]] === 'function' && typeof def[aliases[i][1]] !== 'function') {
        def[aliases[i][1]] = def[aliases[i][0]];
      }
    }
    def.get_setting = function (key, fallback) { return api.settings.get(key, fallback); };
    def.set_setting = function (key, value) { api.settings.set(key, value); };
    def.export_settings = function () { return api.settings.all(); };
    def.import_settings = function (values) { api.settings.import(values); };
    def.add_menu_item = function (descriptor) { return api.menu.add(descriptor); };
    def.remove_menu_item = function (item_id) { return api.menu.remove(item_id); };
    def.add_hook = function (event, options) { return api.hooks.add(event, options); };
    def.remove_hook = function (event, options) { return api.hooks.remove(event, options); };
    def.add_on_send_message_hook = function (priority) { return api.hooks.addSendMessage(priority); };
    def.client = api.client;
    def.logger = api.log;
    def.log = function (message) { api.log.info(message); };
    _set_def(def);
    return def;
  };
  api.plugin = api.define;

  return Object.freeze(api);
})(this);
)JS";

constexpr const char* kMetaKey = "\xFF" "hgpl";
constexpr const char* kDefKey = "\xFF" "hgpl_def";
constexpr const char* kCallbacksKey = "\xFF" "hgpl_cb";

using NativeFn = duk_ret_t (*)(duk_context*);

[[noreturn]] void fatal_handler(void*, const char* message) {
    throw std::runtime_error(message ? message : "duktape fatal error");
}

duk_context* create_sandbox_heap(SandboxGuard* guard) {
    return duk_create_heap(
        sandbox_alloc,
        sandbox_realloc,
        sandbox_free,
        guard,
        fatal_handler);
}

void push_json(duk_context* ctx, const Json& value) {
    const std::string text = value.dump();
    duk_push_lstring(ctx, text.data(), text.size());
    duk_json_decode(ctx, -1);
}

Json pop_json(duk_context* ctx, duk_idx_t index) {
    if (duk_is_undefined(ctx, index) || duk_is_null(ctx, index)) return Json();
    duk_dup(ctx, index);
    const char* encoded = duk_json_encode(ctx, -1);
    Json result;
    if (encoded) {
        std::string error;
        result = Json::parse(encoded, &error);
        if (!error.empty()) result = Json();
    }
    duk_pop(ctx);
    return result;
}

std::string stack_string(duk_context* ctx, duk_idx_t index) {
    const char* text = duk_safe_to_string(ctx, index);
    return text ? std::string(text) : std::string();
}

Bridge* bridge_of(duk_context* ctx) {
    Bridge* bridge = nullptr;
    duk_push_global_stash(ctx);
    if (duk_get_prop_string(ctx, -1, kMetaKey)) {
        bridge = static_cast<Bridge*>(duk_get_pointer(ctx, -1));
    }
    duk_pop_2(ctx);
    return bridge;
}

void define_native(duk_context* ctx, const char* name, NativeFn fn, int nargs) {
    duk_push_c_function(ctx, fn, nargs);
    duk_put_global_string(ctx, name);
}

duk_ret_t js_log(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const int level = duk_get_int(ctx, 0);
    std::string message = stack_string(ctx, 1);
    if (message.size() > 2048) message.resize(2048);
    Host* host = bridge->engine->host_for_bridge();
    if (host) {
        LogLevel mapped = LogLevel::Info;
        if (level == 0) mapped = LogLevel::Debug;
        else if (level == 2) mapped = LogLevel::Warn;
        else if (level >= 3) mapped = LogLevel::Error;
        host->log(mapped, bridge->plugin_id, message);
    }
    return 0;
}

duk_ret_t js_setting_get(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const std::string key = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    Json fallback;
    if (duk_is_string(ctx, 1)) {
        std::string error;
        fallback = Json::parse(duk_get_string(ctx, 1), &error);
    }
    const Json value = bridge->engine->callbacks_for_bridge()->setting_get(
        bridge->plugin_id, key, fallback);
    duk_push_string(ctx, value.dump().c_str());
    return 1;
}

duk_ret_t js_setting_set(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const std::string key = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    Json value;
    if (duk_is_string(ctx, 1)) {
        std::string error;
        value = Json::parse(duk_get_string(ctx, 1), &error);
    }
    bridge->engine->callbacks_for_bridge()->setting_set(bridge->plugin_id, key, value);
    return 0;
}

duk_ret_t js_settings_all(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const Json value = bridge->engine->callbacks_for_bridge()->settings_all(bridge->plugin_id);
    duk_push_string(ctx, value.dump().c_str());
    return 1;
}

duk_ret_t js_settings_import(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    Json values;
    if (duk_is_string(ctx, 0)) {
        std::string error;
        values = Json::parse(duk_get_string(ctx, 0), &error);
    }
    if (!values.is_object()) return 0;
    for (const auto& [key, value] : values.object()) {
        bridge->engine->callbacks_for_bridge()->setting_set(bridge->plugin_id, key, value);
    }
    return 0;
}

duk_ret_t js_hook_add(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const duk_int_t kind = duk_get_int(ctx, 0);
    if (kind < 0 || kind > 4) return 0;
    HookSubscription subscription;
    subscription.plugin_id = bridge->plugin_id;
    subscription.kind = static_cast<HookKind>(kind);
    subscription.event = duk_is_string(ctx, 1) ? duk_get_string(ctx, 1) : "";
    subscription.match_substring = duk_get_boolean(ctx, 2) != 0;
    subscription.priority = duk_get_int(ctx, 3);
    bridge->engine->callbacks_for_bridge()->add_hook(subscription);
    return 0;
}

duk_ret_t js_hook_remove(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const std::string event = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    const bool substring = duk_get_boolean(ctx, 1) != 0;
    bridge->engine->callbacks_for_bridge()->remove_hook(bridge->plugin_id, event, substring);
    return 0;
}

duk_ret_t js_assets_list(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_string(ctx, "[]");
        return 1;
    }
    const Json list = bridge->engine->callbacks_for_bridge()->assets_list(bridge->plugin_id);
    duk_push_string(ctx, list.dump().c_str());
    return 1;
}

duk_ret_t js_asset_read(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_null(ctx);
        return 1;
    }
    const std::string name = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    std::string content;
    std::string error;
    if (!bridge->engine->callbacks_for_bridge()->asset_read(bridge->plugin_id, name, &content, &error)) {
        duk_push_null(ctx);
        return 1;
    }
    duk_push_lstring(ctx, content.data(), content.size());
    return 1;
}

duk_ret_t js_toast(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    std::string text = stack_string(ctx, 0);
    if (text.size() > 512) text.resize(512);
    bridge->engine->callbacks_for_bridge()->ui_toast(bridge->plugin_id, text);
    return 0;
}

duk_ret_t js_alert(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    std::string title = stack_string(ctx, 0);
    std::string body = stack_string(ctx, 1);
    if (title.size() > 256) title.resize(256);
    if (body.size() > 2048) body.resize(2048);
    bridge->engine->callbacks_for_bridge()->ui_alert(bridge->plugin_id, title, body);
    return 0;
}

duk_ret_t js_active_account(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_int(ctx, 0);
        return 1;
    }
    duk_push_int(ctx, bridge->engine->callbacks_for_bridge()->active_account());
    return 1;
}

duk_ret_t js_locale(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_string(ctx, "en");
        return 1;
    }
    const std::string locale = bridge->engine->callbacks_for_bridge()->locale();
    duk_push_string(ctx, locale.c_str());
    return 1;
}

duk_ret_t js_run_on_queue(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const int callback = duk_get_int(ctx, 0);
    if (callback > 0) {
        bridge->engine->callbacks_for_bridge()->schedule(bridge->plugin_id, callback);
    }
    return 0;
}

duk_ret_t js_menu_add(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    Json descriptor;
    if (duk_is_string(ctx, 0)) {
        std::string error;
        descriptor = Json::parse(duk_get_string(ctx, 0), &error);
    }
    if (!descriptor.is_object()) {
        duk_push_string(ctx, "");
        return 1;
    }
    MenuItemRecord item;
    item.plugin_id = bridge->plugin_id;
    item.text = descriptor["text"].as_string();
    item.subtext = descriptor["subtext"].as_string();
    item.icon = descriptor["icon"].as_string();
    item.condition = descriptor["condition"].as_string();
    item.item_id = descriptor["item_id"].as_string();
    if (item.item_id.empty()) {
        item.item_id = bridge->plugin_id + ":" + item.text + ":"
            + std::to_string(bridge->next_callback++);
    }
    item.menu_type = menu_type_from(descriptor["menu_type"].as_string());
    item.priority = descriptor["priority"].as_int(0);
    item.click_callback = descriptor["callback"].as_int(-1);
    bridge->engine->callbacks_for_bridge()->add_menu(item);
    duk_push_string(ctx, item.item_id.c_str());
    return 1;
}

duk_ret_t js_menu_remove(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) return 0;
    const std::string item_id = duk_is_string(ctx, 0) ? duk_get_string(ctx, 0) : "";
    const bool removed = bridge->engine->callbacks_for_bridge()->remove_menu(
        bridge->plugin_id, item_id);
    duk_push_boolean(ctx, removed ? 1 : 0);
    return 1;
}

duk_ret_t js_send_message(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_string(ctx, "blocked: no bridge");
        return 1;
    }
    Json params;
    if (duk_is_string(ctx, 1)) {
        std::string error;
        params = Json::parse(duk_get_string(ctx, 1), &error);
    }
    std::string error;
    const bool ok = bridge->engine->callbacks_for_bridge()->client_send_message(
        bridge->plugin_id, duk_get_int(ctx, 0), params, &error);
    duk_push_string(ctx, ok ? "" : error.c_str());
    return 1;
}

duk_ret_t js_request(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_string(ctx, "{\"error\":\"blocked: no bridge\"}");
        return 1;
    }
    const std::string name = duk_is_string(ctx, 1) ? duk_get_string(ctx, 1) : "";
    Json payload;
    if (duk_is_string(ctx, 2)) {
        std::string error;
        payload = Json::parse(duk_get_string(ctx, 2), &error);
    }
    std::string error;
    const Json response = bridge->engine->callbacks_for_bridge()->client_request(
        bridge->plugin_id, duk_get_int(ctx, 0), name, payload, &error);
    Json output = response;
    if (!error.empty()) {
        Json::Object fields;
        fields["error"] = error;
        output = Json(std::move(fields));
    }
    duk_push_string(ctx, output.dump().c_str());
    return 1;
}

duk_ret_t js_meta(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !bridge->engine) {
        duk_push_string(ctx, "{}");
        return 1;
    }
    const Metadata* meta = bridge->engine->metadata(bridge->plugin_id);
    Json value = Json::Object{};
    if (meta) {
        value["id"] = meta->id;
        value["name"] = meta->name;
        value["version"] = meta->version;
        value["author"] = meta->author;
        value["description"] = meta->description;
        value["icon"] = meta->icon;
        value["category"] = meta->category;
        value["requirements"] = meta->requirements;
        value["app_version"] = meta->app_version;
        value["sdk_version"] = meta->sdk_version;
        value["engine"] = meta->engine;
    }
    duk_push_string(ctx, value.dump().c_str());
    return 1;
}

duk_ret_t js_sdk_version(duk_context* ctx) {
    const std::string version(kSdkVersion);
    duk_push_string(ctx, version.c_str());
    return 1;
}

duk_ret_t js_set_def(duk_context* ctx) {
    if (!duk_is_object(ctx, 0)) return 0;
    duk_push_global_stash(ctx);
    duk_dup(ctx, 0);
    duk_put_prop_string(ctx, -2, kDefKey);
    duk_pop(ctx);
    return 0;
}

duk_ret_t js_callback_register(duk_context* ctx) {
    Bridge* bridge = bridge_of(ctx);
    if (!bridge || !duk_is_function(ctx, 0)) {
        duk_push_int(ctx, -1);
        return 1;
    }
    if (static_cast<std::size_t>(bridge->next_callback) >= bridge->max_callbacks) {
        duk_push_int(ctx, -1);
        return 1;
    }
    const int id = ++bridge->next_callback;
    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, kCallbacksKey);
    duk_push_int(ctx, id);
    duk_dup(ctx, 0);
    duk_put_prop(ctx, -3);
    duk_pop_2(ctx);
    duk_push_int(ctx, id);
    return 1;
}

void install_facade(duk_context* ctx) {
    define_native(ctx, "__hg_log", js_log, 2);
    define_native(ctx, "__hg_setting_get", js_setting_get, 2);
    define_native(ctx, "__hg_setting_set", js_setting_set, 2);
    define_native(ctx, "__hg_settings_all", js_settings_all, 0);
    define_native(ctx, "__hg_settings_import", js_settings_import, 1);
    define_native(ctx, "__hg_hook_add", js_hook_add, 4);
    define_native(ctx, "__hg_hook_remove", js_hook_remove, 2);
    define_native(ctx, "__hg_menu_add", js_menu_add, 1);
    define_native(ctx, "__hg_menu_remove", js_menu_remove, 1);
    define_native(ctx, "__hg_send_message", js_send_message, 2);
    define_native(ctx, "__hg_request", js_request, 3);
    define_native(ctx, "__hg_assets_list", js_assets_list, 0);
    define_native(ctx, "__hg_asset_read", js_asset_read, 1);
    define_native(ctx, "__hg_toast", js_toast, 1);
    define_native(ctx, "__hg_alert", js_alert, 2);
    define_native(ctx, "__hg_active_account", js_active_account, 0);
    define_native(ctx, "__hg_locale", js_locale, 0);
    define_native(ctx, "__hg_run_on_queue", js_run_on_queue, 1);
    define_native(ctx, "__hg_meta", js_meta, 0);
    define_native(ctx, "__hg_sdk_version", js_sdk_version, 0);
    define_native(ctx, "__hg_cb", js_callback_register, 1);
    define_native(ctx, "__hg_set_def", js_set_def, 1);

    // Store internal callback map in the global stash (inaccessible to plugin JS).
    duk_push_global_stash(ctx);
    duk_push_object(ctx);
    duk_put_prop_string(ctx, -2, kCallbacksKey);
    duk_pop(ctx);
}

bool eval_sandboxed(
    duk_context* ctx,
    SandboxGuard* guard,
    int timeout_ms,
    const char* what,
    std::string_view source,
    std::string* error) {
    try {
        TimeoutScope scope(guard, timeout_ms);
        if (duk_peval_lstring(ctx, source.data(), source.size()) != 0) {
            if (error) {
                if (guard && guard->timed_out) {
                    *error = std::string(what) + ": execution timeout exceeded";
                } else if (guard && guard->oom_hit) {
                    *error = std::string(what) + ": memory limit exceeded";
                } else {
                    *error = std::string(what) + ": " + stack_string(ctx, -1);
                }
            }
            duk_pop(ctx);
            return false;
        }
        duk_pop(ctx);
        if (error) error->clear();
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = std::string(what) + ": sandbox fatal: " + ex.what();
        return false;
    }
}

bool push_entry(duk_context* ctx, std::string_view entry) {
    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, kDefKey);
    duk_remove(ctx, -2); // drop stash, keep def
    if (!duk_is_object(ctx, -1)) {
        duk_pop(ctx);
        return false;
    }
    duk_get_prop_string(ctx, -1, std::string(entry).c_str());
    if (!duk_is_function(ctx, -1)) {
        duk_pop_2(ctx);
        return false;
    }
    duk_insert(ctx, -2);
    return true;
}

bool push_callback(duk_context* ctx, int callback_id) {
    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, kCallbacksKey);
    duk_remove(ctx, -2); // drop stash
    if (!duk_is_object(ctx, -1)) {
        duk_pop(ctx);
        return false;
    }
    duk_push_int(ctx, callback_id);
    if (!duk_get_prop(ctx, -2) || !duk_is_function(ctx, -1)) {
        duk_pop_2(ctx);
        return false;
    }
    duk_remove(ctx, -2); // drop callbacks table, leave function
    return true;
}

} // namespace

JsEngine::JsEngine(Host* host, EngineCallbacks* callbacks) : host_(host), callbacks_(callbacks) {}

JsEngine::~JsEngine() {
    for (auto& [id, instance] : instances_) {
        if (instance.ctx) duk_destroy_heap(instance.ctx);
        delete instance.bridge;
        delete instance.guard;
    }
    instances_.clear();
}

JsEngine::Instance* JsEngine::find(std::string_view plugin_id) {
    auto it = instances_.find(plugin_id);
    return it == instances_.end() ? nullptr : &it->second;
}

const JsEngine::Instance* JsEngine::find(std::string_view plugin_id) const {
    auto it = instances_.find(plugin_id);
    return it == instances_.end() ? nullptr : &it->second;
}

bool JsEngine::load(const PluginRecord& record, std::string_view source, std::string* error) {
    if (loaded(record.meta.id)) {
        if (error) *error = "plugin already loaded";
        return false;
    }
    auto guard = std::make_unique<SandboxGuard>();
    guard->max_memory_bytes = policy_.max_memory_bytes;

    duk_context* ctx = create_sandbox_heap(guard.get());
    if (!ctx) {
        if (error) *error = "duktape heap allocation failed";
        return false;
    }

    auto bridge = std::make_unique<Bridge>();
    bridge->engine = this;
    bridge->plugin_id = record.meta.id;
    bridge->max_callbacks = policy_.max_callbacks_per_plugin;

    duk_push_global_stash(ctx);
    duk_push_pointer(ctx, bridge.get());
    duk_put_prop_string(ctx, -2, kMetaKey);
    duk_pop(ctx);

    install_facade(ctx);

    Instance instance;
    instance.ctx = ctx;
    instance.bridge = bridge.release();
    instance.guard = guard.release();
    instance.meta = record.meta;

    instances_[record.meta.id] = instance;

    if (!eval_sandboxed(ctx, instance.guard, policy_.load_timeout_ms, "sdk prelude", kPrelude, error)
        || !eval_sandboxed(ctx, instance.guard, policy_.load_timeout_ms, "plugin source", source, error)) {
        unload(record.meta.id);
        return false;
    }

    duk_push_global_stash(ctx);
    duk_get_prop_string(ctx, -1, kDefKey);
    const bool defined = duk_is_object(ctx, -1);
    duk_pop_2(ctx);
    if (!defined) {
        if (error) *error = "plugin source never called hg.define({...})";
        unload(record.meta.id);
        return false;
    }
    instances_[record.meta.id].evaluated = true;
    if (error) error->clear();
    return true;
}

void JsEngine::unload(std::string_view plugin_id) {
    auto it = instances_.find(plugin_id);
    if (it == instances_.end()) return;
    if (it->second.ctx) duk_destroy_heap(it->second.ctx);
    delete it->second.bridge;
    delete it->second.guard;
    instances_.erase(it);
}

bool JsEngine::loaded(std::string_view plugin_id) const { return find(plugin_id) != nullptr; }

bool JsEngine::call_lifecycle(std::string_view plugin_id, std::string_view entry, std::string* error) {
    Instance* instance = find(plugin_id);
    if (!instance) {
        if (error) *error = "plugin not loaded";
        return false;
    }
    duk_context* ctx = instance->ctx;
    if (!push_entry(ctx, entry)) {
        if (error) error->clear();
        return false;
    }
    try {
        TimeoutScope scope(instance->guard, policy_.load_timeout_ms);
        if (duk_pcall_method(ctx, 0) != 0) {
            if (error) *error = std::string(entry) + ": " + stack_string(ctx, -1);
            duk_pop(ctx);
            return false;
        }
        duk_pop(ctx);
        if (error) error->clear();
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = std::string(entry) + ": sandbox fatal: " + ex.what();
        return false;
    }
}

bool JsEngine::call_app_event(std::string_view plugin_id, std::string_view event, std::string* error) {
    Instance* instance = find(plugin_id);
    if (!instance) {
        if (error) *error = "plugin not loaded";
        return false;
    }
    duk_context* ctx = instance->ctx;
    if (!push_entry(ctx, "on_app_event")) {
        if (error) error->clear();
        return true;
    }
    duk_push_string(ctx, std::string(event).c_str());
    try {
        TimeoutScope scope(instance->guard, policy_.call_timeout_ms);
        if (duk_pcall_method(ctx, 1) != 0) {
            if (error) *error = "on_app_event: " + stack_string(ctx, -1);
            duk_pop(ctx);
            return false;
        }
        duk_pop(ctx);
        if (error) error->clear();
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = std::string("on_app_event: sandbox fatal: ") + ex.what();
        return false;
    }
}

std::vector<SettingItem> JsEngine::settings(std::string_view plugin_id, std::string* error) {
    std::vector<SettingItem> result;
    Instance* instance = find(plugin_id);
    if (!instance) {
        if (error) *error = "plugin not loaded";
        return result;
    }
    duk_context* ctx = instance->ctx;
    if (!push_entry(ctx, "create_settings")) {
        if (error) error->clear();
        return result;
    }
    try {
        TimeoutScope scope(instance->guard, policy_.call_timeout_ms);
        if (duk_pcall_method(ctx, 0) != 0) {
            if (error) *error = "create_settings: " + stack_string(ctx, -1);
            duk_pop(ctx);
            return result;
        }
        if (duk_is_array(ctx, -1)) {
            const Json descriptors = pop_json(ctx, -1);
            for (const auto& descriptor : descriptors.array()) {
                if (descriptor.is_object()) result.push_back(SettingItem::from_descriptor(descriptor));
            }
        }
        duk_pop(ctx);
        if (error) error->clear();
        return result;
    } catch (const std::exception& ex) {
        if (error) *error = std::string("create_settings: sandbox fatal: ") + ex.what();
        return result;
    }
}

std::vector<SettingItem> JsEngine::settings_sub_page(
    std::string_view plugin_id,
    int callback_id,
    std::string* error) {
    std::vector<SettingItem> result;
    Instance* instance = find(plugin_id);
    if (!instance) {
        if (error) *error = "plugin not loaded";
        return result;
    }
    duk_context* ctx = instance->ctx;
    if (!push_callback(ctx, callback_id)) {
        if (error) *error = "sub-page callback not found";
        return result;
    }
    try {
        TimeoutScope scope(instance->guard, policy_.call_timeout_ms);
        if (duk_pcall(ctx, 0) != 0) {
            if (error) *error = "create_sub_fragment: " + stack_string(ctx, -1);
            duk_pop(ctx);
            return result;
        }
        const Json descriptors = pop_json(ctx, -1);
        duk_pop(ctx);
        if (descriptors.is_array()) {
            for (const auto& descriptor : descriptors.array()) {
                if (descriptor.is_object()) result.push_back(SettingItem::from_descriptor(descriptor));
            }
        }
        if (error) error->clear();
        return result;
    } catch (const std::exception& ex) {
        if (error) *error = std::string("create_sub_fragment: sandbox fatal: ") + ex.what();
        return result;
    }
}

void JsEngine::invoke_callback_noargs(std::string_view plugin_id, int callback_id) {
    Instance* instance = find(plugin_id);
    if (!instance || callback_id < 0) return;
    duk_context* ctx = instance->ctx;
    if (!push_callback(ctx, callback_id)) return;
    try {
        TimeoutScope scope(instance->guard, policy_.call_timeout_ms);
        if (duk_pcall(ctx, 0) != 0) {
            if (host_) host_->log(LogLevel::Error, plugin_id, stack_string(ctx, -1));
        }
        duk_pop(ctx);
    } catch (const std::exception& ex) {
        if (host_) host_->log(LogLevel::Error, plugin_id, std::string("sandbox fatal: ") + ex.what());
    }
}

HookResult JsEngine::run_hook(
    std::string_view plugin_id,
    HookKind kind,
    std::string_view event,
    int account,
    const Json& input,
    const Json* error_object,
    std::string* error) {
    HookResult result;
    Instance* instance = find(plugin_id);
    if (!instance) {
        if (error) *error = "plugin not loaded";
        return result;
    }
    const char* entry = "pre_request_hook";
    switch (kind) {
    case HookKind::PreRequest: entry = "pre_request_hook"; break;
    case HookKind::PostRequest: entry = "post_request_hook"; break;
    case HookKind::Update: entry = "on_update_hook"; break;
    case HookKind::Updates: entry = "on_updates_hook"; break;
    case HookKind::SendMessage: entry = "on_send_message_hook"; break;
    }

    duk_context* ctx = instance->ctx;
    if (!push_entry(ctx, entry)) {
        if (error) error->clear();
        return result;
    }

    int nargs = 0;
    if (kind == HookKind::SendMessage) {
        duk_push_int(ctx, account);
        push_json(ctx, input);
        nargs = 2;
    } else {
        duk_push_string(ctx, std::string(event).c_str());
        duk_push_int(ctx, account);
        push_json(ctx, input);
        nargs = 3;
        if (kind == HookKind::PostRequest) {
            push_json(ctx, error_object ? *error_object : Json());
            nargs = 4;
        }
    }

    try {
        TimeoutScope scope(instance->guard, policy_.call_timeout_ms);
        if (duk_pcall_method(ctx, nargs) != 0) {
            if (error) *error = std::string(entry) + ": " + stack_string(ctx, -1);
            duk_pop(ctx);
            return result;
        }

        const Json returned = pop_json(ctx, -1);
        duk_pop(ctx);
        if (!returned.is_object()) {
            if (error) error->clear();
            return result;
        }
        result.strategy = hook_strategy_from(returned["strategy"].as_string());
        switch (kind) {
        case HookKind::PreRequest: result.payload = returned["request"]; break;
        case HookKind::PostRequest: result.payload = returned["response"]; break;
        case HookKind::Update: result.payload = returned["update"]; break;
        case HookKind::Updates: result.payload = returned["updates"]; break;
        case HookKind::SendMessage: result.payload = returned["params"]; break;
        }
        if (result.replaces() && result.payload.is_null()) result.strategy = HookStrategy::Default;
        if (error) error->clear();
        return result;
    } catch (const std::exception& ex) {
        if (error) *error = std::string(entry) + ": sandbox fatal: " + ex.what();
        return result;
    }
}

void JsEngine::invoke_callback(std::string_view plugin_id, int callback_id, const Json& value) {
    Instance* instance = find(plugin_id);
    if (!instance || callback_id < 0) return;
    duk_context* ctx = instance->ctx;
    if (!push_callback(ctx, callback_id)) return;
    push_json(ctx, value);
    try {
        TimeoutScope scope(instance->guard, policy_.call_timeout_ms);
        if (duk_pcall(ctx, 1) != 0) {
            if (host_) host_->log(LogLevel::Error, plugin_id, stack_string(ctx, -1));
        }
        duk_pop(ctx);
    } catch (const std::exception& ex) {
        if (host_) host_->log(LogLevel::Error, plugin_id, std::string("sandbox fatal: ") + ex.what());
    }
}

const Metadata* JsEngine::metadata(std::string_view plugin_id) const {
    const Instance* instance = find(plugin_id);
    return instance ? &instance->meta : nullptr;
}

bool check_plugin_source(std::string_view source, std::string* error) {
    const SecurityScanResult scan = security::scan_plugin_source(source);
    if (!scan.allowed) {
        if (error) {
            *error = "security check failed: " + (scan.blocked_reasons.empty()
                ? std::string("blocked pattern")
                : scan.blocked_reasons.front());
        }
        return false;
    }
    SandboxGuard guard;
    guard.max_memory_bytes = 8u * 1024u * 1024u;
    duk_context* ctx = create_sandbox_heap(&guard);
    if (!ctx) {
        if (error) *error = "duktape heap allocation failed";
        return false;
    }
    install_facade(ctx);
    const bool prelude_ok = eval_sandboxed(ctx, &guard, 500, "sdk prelude", kPrelude, error);
    const bool ok = prelude_ok && eval_sandboxed(ctx, &guard, 500, "syntax", source, error);
    duk_destroy_heap(ctx);
    return ok;
}

} // namespace hgpl
