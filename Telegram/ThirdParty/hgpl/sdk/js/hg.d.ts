// TypeScript definitions for hgpl plugins running inside HorusGram Desktop.
// Editors pick these up with a jsconfig/tsconfig that includes this file.
// Mirrors the exteraGram 1.4.6.3 plugin contract; docs/EXTERA-SDK-MAP.md lists
// what carries over and what is desktop-impossible.

declare interface HgMetadata {
    id: string;
    name: string;
    version: string;
    author: string;
    description: string;
    icon: string;
    category: string;
    requirements: string;
    app_version: string;
    sdk_version: string;
    engine: string;
}

declare interface HgHookResult {
    strategy?: 'DEFAULT' | 'CANCEL' | 'MODIFY' | 'MODIFY_FINAL';
    request?: unknown;
    response?: unknown;
    update?: unknown;
    updates?: unknown;
    params?: unknown;
}

declare interface HgSettingBase {
    key?: string;
    text?: string;
    subtext?: string;
    icon?: string;
    link_alias?: string;
    /** camelCase aliases are accepted as well */
    linkAlias?: string;
    default?: unknown;
    accent?: boolean;
    red?: boolean;
    on_change?: (value: unknown) => void;
    onChange?: (value: unknown) => void;
    on_click?: (value: unknown) => void;
    onClick?: (value: unknown) => void;
    on_long_click?: () => void;
    onLongClick?: () => void;
    create_sub_fragment?: () => object[];
    createSubFragment?: () => object[];
    link?: string;
}

declare interface HgSwitchOptions extends HgSettingBase {
    default?: boolean;
    onChange?: (value: boolean) => void;
}

declare interface HgSelectorOptions extends HgSettingBase {
    default?: number;
    items: string[];
    onChange?: (index: number) => void;
}

declare interface HgInputOptions extends HgSettingBase {
    default?: string;
    onChange?: (value: string) => void;
}

declare interface HgEditTextOptions extends HgSettingBase {
    hint?: string;
    default?: string;
    multiline?: boolean;
    max_length?: number;
    maxLength?: number;
    mask?: string;
}

declare interface HgCustomOptions extends HgSettingBase {
    /** Desktop factory: receives no arguments, returns an opaque row description. */
    factory?: (() => unknown) | unknown;
    factory_args?: unknown[];
    view?: unknown;
    item?: unknown;
}

declare interface HgMenuItemDescriptor {
    menu_type:
        | 'message_context_menu'
        | 'drawer_menu'
        | 'main_menu'
        | 'chat_action_menu'
        | 'profile_action_menu';
    text: string;
    subtext?: string;
    icon?: string;
    /** MVEL in exteraGram; preserved for the host, not evaluated by hgpl. */
    condition?: string;
    priority?: number;
    item_id?: string;
    on_click?: (context: Record<string, any>) => void;
    onClick?: (context: Record<string, any>) => void;
}

declare interface HgClientAccount {
    account: number;
    sendMessage(params: Record<string, unknown>): string; // "" on success
    send_message(params: Record<string, unknown>): string;
    request(name: string, payload?: Record<string, unknown>): any;
    activeAccount(): number;
    runOnQueue(fn: () => void): boolean;
    run_on_queue(fn: () => void): boolean;
}

declare interface HgClient {
    (account?: number): HgClientAccount;
    sendMessage(account: number, params: Record<string, unknown>): string;
    request(account: number, name: string, payload?: Record<string, unknown>): any;
    activeAccount(): number;
    runOnQueue(fn: () => void): boolean;
}

declare interface HgPluginDefinition {
    onLoad?: () => void;
    on_plugin_load?: () => void;
    onUnload?: () => void;
    on_plugin_unload?: () => void;
    onAppEvent?: (event: 'app_start' | 'app_stop' | 'app_pause' | 'app_resume') => void;
    on_app_event?: (event: string) => void;
    createSettings?: () => object[];
    create_settings?: () => object[];
    preRequestHook?: (requestName: string, account: number, request: any) => HgHookResult | void;
    pre_request_hook?: (requestName: string, account: number, request: any) => HgHookResult | void;
    postRequestHook?: (requestName: string, account: number, response: any, error: any) => HgHookResult | void;
    post_request_hook?: (requestName: string, account: number, response: any, error: any) => HgHookResult | void;
    onUpdateHook?: (updateName: string, account: number, update: any) => HgHookResult | void;
    on_update_hook?: (updateName: string, account: number, update: any) => HgHookResult | void;
    onUpdatesHook?: (containerName: string, account: number, updates: any) => HgHookResult | void;
    on_updates_hook?: (containerName: string, account: number, updates: any) => HgHookResult | void;
    onSendMessageHook?: (account: number, params: any) => HgHookResult | void;
    on_send_message_hook?: (account: number, params: any) => HgHookResult | void;

    // Helpers installed by hg.define().
    get_setting?<T>(key: string, fallback: T): T;
    set_setting?(key: string, value: unknown): void;
    export_settings?(): Record<string, unknown>;
    import_settings?(values: Record<string, unknown>): void;
    add_hook?(
        event: string,
        options?: { substring?: boolean; match_substring?: boolean; priority?: number },
    ): boolean;
    remove_hook?(event: string, options?: { match_substring?: boolean; substring?: boolean }): boolean;
    add_on_send_message_hook?(priority?: number): boolean;
    add_menu_item?(descriptor: HgMenuItemDescriptor): string;
    remove_menu_item?(itemId: string): boolean;
    client?: HgClient;
    logger: HgLogger;
    log?(message: string): void;
}

declare interface HgLogger {
    debug(message: string, ...args: unknown[]): void;
    info(message: string, ...args: unknown[]): void;
    warn(message: string, ...args: unknown[]): void;
    error(message: string, ...args: unknown[]): void;
    exception(message: string, ...args: unknown[]): void;
    dump(value: unknown): void;
}

declare interface HgAssets {
    list(): string[];
    exists(name: string): boolean;
    read(name: string): string | null;
    readJson(name: string): unknown | null;
}

declare interface HgStrings {
    add(locale: string, table: Record<string, string>): HgStrings;
    get(key: string, fallback?: string): string;
    locale(): string;
}

declare interface Hg {
    meta: HgMetadata;
    plugin_id: string;
    version: string;
    json: { encode(value: unknown): string; decode(text: string): unknown };
    HookStrategy: {
        DEFAULT: 'DEFAULT';
        CANCEL: 'CANCEL';
        MODIFY: 'MODIFY';
        MODIFY_FINAL: 'MODIFY_FINAL';
    };
    AppEvent: { START: 'app_start'; STOP: 'app_stop'; PAUSE: 'app_pause'; RESUME: 'app_resume' };
    MenuType: {
        MESSAGE_CONTEXT_MENU: 'message_context_menu';
        DRAWER_MENU: 'drawer_menu';
        MAIN_MENU: 'main_menu';
        CHAT_ACTION_MENU: 'chat_action_menu';
        PROFILE_ACTION_MENU: 'profile_action_menu';
    };
    log: HgLogger;
    settings: {
        get<T>(key: string, fallback?: T): T;
        set(key: string, value: unknown): void;
        all(): Record<string, unknown>;
        import(values: Record<string, unknown>): void;
    };
    hooks: {
        add(
            event: string,
            options?: { substring?: boolean; match_substring?: boolean; priority?: number },
        ): boolean;
        remove(event: string, options?: { match_substring?: boolean; substring?: boolean }): boolean;
        addSendMessage(priority?: number): boolean;
    };
    menu: {
        add(descriptor: HgMenuItemDescriptor): string;
        remove(itemId: string): boolean;
    };
    client: HgClient;
    assets: HgAssets;
    strings: HgStrings;
    ui: {
        Header(options: HgSettingBase): object;
        Divider(options?: HgSettingBase): object;
        Switch(options: HgSwitchOptions): object;
        Selector(options: HgSelectorOptions): object;
        Input(options: HgInputOptions): object;
        Text(options: HgSettingBase): object;
        EditText(options: HgEditTextOptions): object;
        Custom(options: HgCustomOptions): object;
        toast(text: string): void;
        bulletin(text: string): void;
        alert(title: string, text: string): void;
    };
    HookResult(options?: HgHookResult): HgHookResult;
    MenuItemData(options: HgMenuItemDescriptor): HgMenuItemDescriptor;
    define(definition: HgPluginDefinition): HgPluginDefinition;
    plugin(definition: HgPluginDefinition): HgPluginDefinition;
}

declare const hg: Hg;
