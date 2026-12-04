// This is the source code of HorusGram for Desktop.
//
// Native Settings section for hardened HorusGram plugins (hgpl).
#include "ayu/ui/settings/settings_plugins.h"

#include "ayu/ui/settings/settings_main.h"
#include "core/file_utilities.h"
#include "hgpl/controller.h"
#include "hgpl/hgpl_bridge.h"
#include "hgpl/security.h"
#include "lang/lang_instance.h"
#include "lang_auto.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>

#include <algorithm>
#include <filesystem>
#include <vector>

namespace Settings {

using namespace Builder;

namespace {

[[nodiscard]] bool UsesRussian() {
	const auto &lang = Lang::GetInstance();
	return lang.id().startsWith(u"ru"_q) || lang.baseId().startsWith(u"ru"_q);
}

[[nodiscard]] QString Tr(const QString &en, const QString &ru) {
	return UsesRussian() ? ru : en;
}

[[nodiscard]] rpl::producer<QString> Label(const QString &en, const QString &ru) {
	return rpl::single(Tr(en, ru));
}

void ShowSecurityLogBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(Label(u"Plugin Security Log"_q, u"Журнал безопасности плагинов"_q));
		box->setWidth(st::boxWideWidth);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });

		const auto hg = Hgpl::Controller();
		const auto events = hg ? hg->security_events() : std::vector<hgpl::SecurityEvent>{};
		if (events.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				Tr(
					u"No blocked security violations recorded.\n\nAccount protection is active: plugins are blocked from accessing auth/2FA, sessions, Telegram 777000 login codes, Stars/gifts, WebView tokens, background sending, and raw MTProto requests."_q,
					u"Заблокированных нарушений не зафиксировано.\n\nЗащита аккаунта активна: плагинам закрыт доступ к auth/2FA, сессиям, кодам входа от Telegram (777000), Stars/подаркам, WebView-токенам, фоновой отправке сообщений и сырым MTProto-запросам."_q),
				st::boxLabel));
			return;
		}
		for (auto it = events.rbegin(); it != events.rend(); ++it) {
			const auto dt = QDateTime::fromSecsSinceEpoch(it->timestamp)
				.toString(u"HH:mm:ss"_q);
			const auto line = u"[%1] %2 - %3\n%4"_q
				.arg(dt)
				.arg(QString::fromStdString(it->plugin_id))
				.arg(QString::fromStdString(it->action))
				.arg(QString::fromStdString(it->reason));
			box->addRow(
				object_ptr<Ui::FlatLabel>(box, line, st::boxDividerLabel),
				QMargins(
					st::boxRowPadding.left(),
					st::defaultVerticalListSkip,
					st::boxRowPadding.right(),
					st::defaultVerticalListSkip));
		}
	}));
}

void ShowPluginSettingsBox(
		not_null<Window::SessionController*> controller,
		const std::string &pluginId,
		int subPageCallback = -1) {
	const auto hg = Hgpl::Controller();
	if (!hg) {
		return;
	}
	const auto recordPtr = hg->plugin(pluginId);
	if (!recordPtr) {
		return;
	}
	const auto record = *recordPtr;

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(QString::fromStdString(record.meta.name)));
		box->setWidth(st::boxWideWidth);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });

		const auto container = box->verticalLayout();

		if (subPageCallback < 0) {
			auto info = u"%1  v%2"_q
				.arg(QString::fromStdString(record.meta.id))
				.arg(QString::fromStdString(record.meta.version));
			if (!record.meta.author.empty()) {
				info += u" • "_q + QString::fromStdString(record.meta.author);
			}
			if (!record.meta.description.empty()) {
				info += u"\n"_q + QString::fromStdString(record.meta.description);
			}
			if (!record.error.empty()) {
				info += u"\n\n"_q + Tr(u"Error: "_q, u"Ошибка: "_q)
					+ QString::fromStdString(record.error);
			}
			box->addRow(object_ptr<Ui::FlatLabel>(box, info, st::boxDividerLabel));
			Ui::AddSkip(container);

			const auto toggleRevert = box->lifetime().make_state<rpl::event_stream<bool>>();
			const auto toggleBtn = AddButtonWithIcon(
				container,
				Label(u"Enabled"_q, u"Включён"_q),
				st::settingsButtonNoIcon);
			toggleBtn->toggleOn(
				rpl::single(record.enabled) | rpl::then(toggleRevert->events()));
			toggleBtn->toggledValue(
			) | rpl::skip(1) | rpl::on_next([=](bool enabled) {
				auto *ctrl = Hgpl::Controller();
				if (!ctrl) {
					return;
				}
				std::string err;
				if (!ctrl->set_enabled(pluginId, enabled, &err)) {
					controller->show(Ui::MakeInformBox(QString::fromStdString(err)));
					toggleRevert->fire(false);
				}
			}, toggleBtn->lifetime());

			AddButtonWithIcon(
				container,
				Label(u"Reload plugin"_q, u"Перезагрузить плагин"_q),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				auto *ctrl = Hgpl::Controller();
				if (!ctrl) {
					return;
				}
				std::string err;
				if (!ctrl->reload_plugin(pluginId, &err)) {
					controller->show(Ui::MakeInformBox(QString::fromStdString(err)));
				} else {
					Ui::Toast::Show(Tr(u"Plugin reloaded"_q, u"Плагин перезагружен"_q));
					box->closeBox();
				}
			});

			AddButtonWithIcon(
				container,
				Label(u"Remove plugin"_q, u"Удалить плагин"_q),
				st::settingsAttentionButton
			)->setClickedCallback([=] {
				controller->show(Ui::MakeConfirmBox({
					.text = Tr(
						u"Delete plugin \"%1\" and its settings?"_q,
						u"Удалить плагин «%1» и его настройки?"_q)
						.arg(QString::fromStdString(record.meta.name)),
					.confirmed = [=](Fn<void()> closeConfirm) {
						closeConfirm();
						if (auto *ctrl = Hgpl::Controller()) {
							std::string err;
							if (!ctrl->remove_plugin(pluginId, &err)) {
								controller->show(Ui::MakeInformBox(QString::fromStdString(err)));
							} else {
								Ui::Toast::Show(Tr(u"Plugin removed"_q, u"Плагин удалён"_q));
							}
						}
						box->closeBox();
					},
					.confirmText = Label(u"Delete"_q, u"Удалить"_q),
					.confirmStyle = &st::attentionBoxButton,
				}));
			});
		}

		if (record.state != hgpl::PluginState::Loaded) {
			return;
		}

		std::string modelErr;
		const auto items = (subPageCallback < 0)
			? hg->settings_model(pluginId, &modelErr)
			: hg->settings_sub_page(pluginId, subPageCallback, &modelErr);
		if (!modelErr.empty()) {
			Ui::AddSkip(container);
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				QString::fromStdString(modelErr),
				st::boxDividerLabel));
			return;
		}
		if (items.empty()) {
			return;
		}

		Ui::AddSkip(container);
		Ui::AddDivider(container);
		Ui::AddSkip(container);

		for (const auto &item : items) {
			const auto text = QString::fromStdString(item.text);
			const auto subtext = QString::fromStdString(item.subtext);
			const auto key = item.key;

			switch (item.type) {
			case hgpl::SettingType::Header: {
				Ui::AddSubsectionTitle(container, rpl::single(text));
				break;
			}
			case hgpl::SettingType::Divider: {
				if (text.isEmpty()) {
					Ui::AddDivider(container);
				} else {
					Ui::AddDividerText(container, rpl::single(text));
				}
				break;
			}
			case hgpl::SettingType::Switch: {
				const auto current = hg->setting_value(pluginId, key, item.value).as_bool(false);
				const auto btn = AddButtonWithIcon(
					container,
					rpl::single(text),
					st::settingsButtonNoIcon);
				btn->toggleOn(rpl::single(current));
				const auto cbId = item.callback;
				btn->toggledValue(
				) | rpl::skip(1) | rpl::on_next([=](bool checked) {
					if (auto *ctrl = Hgpl::Controller()) {
						ctrl->set_setting(pluginId, key, hgpl::Json(checked));
						if (cbId >= 0) {
							ctrl->invoke_callback(pluginId, cbId, hgpl::Json(checked));
						}
					}
				}, btn->lifetime());
				if (!subtext.isEmpty()) {
					Ui::AddDividerText(container, rpl::single(subtext));
				}
				break;
			}
			case hgpl::SettingType::Selector: {
				const auto options = std::make_shared<std::vector<QString>>();
				for (const auto &opt : item.items) {
					options->push_back(QString::fromStdString(opt));
				}
				if (options->empty()) {
					break;
				}
				const auto initial = std::clamp(
					hg->setting_value(pluginId, key, item.value).as_int(0),
					0,
					int(options->size()) - 1);
				const auto selected = container->lifetime().make_state<rpl::variable<int>>(initial);
				const auto cbId = item.callback;
				AddButtonWithLabel(
					container,
					rpl::single(text),
					selected->value() | rpl::map([options](int idx) {
						return (idx >= 0 && idx < int(options->size()))
							? (*options)[idx]
							: QString();
					}),
					st::settingsButtonNoIcon
				)->setClickedCallback([=] {
					controller->show(Box([=](not_null<Ui::GenericBox*> choiceBox) {
						SingleChoiceBox(choiceBox, {
							.title = rpl::single(text),
							.options = *options,
							.initialSelection = selected->current(),
							.callback = [=](int chosen) {
								*selected = chosen;
								if (auto *ctrl = Hgpl::Controller()) {
									ctrl->set_setting(pluginId, key, hgpl::Json(chosen));
									if (cbId >= 0) {
										ctrl->invoke_callback(pluginId, cbId, hgpl::Json(chosen));
									}
								}
							},
						});
					}));
				});
				break;
			}
			case hgpl::SettingType::Input:
			case hgpl::SettingType::EditText: {
				const auto currentVal = QString::fromStdString(
					hg->setting_value(pluginId, key, item.value).as_string());
				const auto placeholder = item.hint.empty()
					? text
					: QString::fromStdString(item.hint);
				const auto mode = (item.type == hgpl::SettingType::EditText && item.multiline)
					? Ui::InputField::Mode::MultiLine
					: Ui::InputField::Mode::NoNewlines;
				if (!text.isEmpty()) {
					box->addRow(object_ptr<Ui::FlatLabel>(box, text, st::boxDividerLabel));
				}
				const auto field = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					mode,
					rpl::single(placeholder),
					currentVal));
				if (item.max_length > 0) {
					field->setMaxLength(item.max_length);
				}
				const auto cbId = item.callback;
				field->changes() | rpl::on_next([=] {
					const auto val = field->getLastText().toStdString();
					if (auto *ctrl = Hgpl::Controller()) {
						ctrl->set_setting(pluginId, key, hgpl::Json(val));
						if (cbId >= 0) {
							ctrl->invoke_callback(pluginId, cbId, hgpl::Json(val));
						}
					}
				}, field->lifetime());
				break;
			}
			case hgpl::SettingType::Text: {
				const auto &btnSt = item.red
					? st::settingsAttentionButton
					: st::settingsButtonNoIcon;
				const auto btn = subtext.isEmpty()
					? AddButtonWithIcon(container, rpl::single(text), btnSt)
					: AddButtonWithLabel(
						container,
						rpl::single(text),
						rpl::single(subtext),
						btnSt);
				const auto subCb = item.sub_page_callback;
				const auto clickCb = item.callback;
				if (subCb >= 0 || clickCb >= 0) {
					btn->setClickedCallback([=] {
						if (subCb >= 0) {
							ShowPluginSettingsBox(controller, pluginId, subCb);
						} else if (auto *ctrl = Hgpl::Controller()) {
							ctrl->invoke_callback(pluginId, clickCb, ctrl->settings_all_of(pluginId));
						}
					});
				}
				break;
			}
			case hgpl::SettingType::Custom: {
				if (!text.isEmpty()) {
					box->addRow(object_ptr<Ui::FlatLabel>(box, text, st::boxDividerLabel));
				}
				break;
			}
			}
		}
	}));
}

void BuildSecuritySection(SectionBuilder &builder) {
	const auto controller = builder.controller();

	builder.addSubsectionTitle(Label(
		u"Account protection"_q,
		u"Защита аккаунта"_q));
	builder.addDividerText(Label(
		u"HorusGram Security Shield is always active: plugins cannot access auth/2FA, active sessions, Telegram 777000 login codes, Stars/gifts, WebView tokens, background message sending, or raw MTProto requests. Sandbox limits: 16 MB RAM, 150 ms execution timeout, static pre-install scan."_q,
		u"Щит безопасности HorusGram всегда активен: плагинам заблокирован доступ к auth/2FA, сессиям, кодам входа от Telegram (777000), Stars/подаркам, WebView-токенам, фоновой отправке сообщений и сырым MTProto-запросам. Песочница: лимит 16 МБ ОЗУ, таймаут 150 мс, статическая проверка перед установкой."_q));
	builder.addSkip();
	builder.addButton({
		.id = u"hoursgram/pluginsSecurityLog"_q,
		.title = Label(u"Security log"_q, u"Журнал безопасности"_q),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			ShowSecurityLogBox(controller);
		},
	});
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();
}

void BuildActionsSection(SectionBuilder &builder) {
	const auto controller = builder.controller();
	const auto parent = static_cast<QWidget*>(builder.container());

	builder.addSubsectionTitle(Label(u"Manage plugins"_q, u"Управление плагинами"_q));
	builder.addButton({
		.id = u"hoursgram/pluginsInstall"_q,
		.title = Label(
			u"Install plugin (.plugin / .zip)"_q,
			u"Установить плагин (.plugin / .zip)"_q),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			auto filters = QStringList{
				u"HorusGram Plugins (*.plugin *.zip)"_q,
				FileDialog::AllFilesFilter(),
			};
			const auto chosen = crl::guard(controller, [=](
					const FileDialog::OpenResult &result) {
				if (result.paths.isEmpty()) {
					return;
				}
				auto *hg = Hgpl::Controller();
				if (!hg) {
					return;
				}
				const auto path = std::filesystem::path(
					result.paths.front().toStdU16String());
				std::string installedId;
				std::string err;
				if (!hg->install_from_file(path, &installedId, &err)) {
					controller->show(Ui::MakeInformBox(
						Tr(u"Installation blocked:\n\n"_q, u"Установка заблокирована:\n\n"_q)
						+ QString::fromStdString(err)));
					return;
				}
				Ui::Toast::Show(
					Tr(u"Plugin installed: "_q, u"Плагин установлен: "_q)
					+ QString::fromStdString(installedId));
			});
			FileDialog::GetOpenPath(
				parent,
				Tr(u"Choose plugin file"_q, u"Выберите файл плагина"_q),
				filters.join(u";;"_q),
				chosen);
		},
	});
	builder.addButton({
		.id = u"hoursgram/pluginsOpenFolder"_q,
		.title = Label(u"Open plugins folder"_q, u"Открыть папку плагинов"_q),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			const auto dir = Hgpl::PluginsDir();
			QDir().mkpath(dir);
			QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
		},
	});
	builder.addButton({
		.id = u"hoursgram/pluginsRescan"_q,
		.title = Label(u"Rescan plugins"_q, u"Обновить список плагинов"_q),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			if (auto *hg = Hgpl::Controller()) {
				std::string err;
				if (!hg->rescan(&err)) {
					controller->show(Ui::MakeInformBox(QString::fromStdString(err)));
				} else {
					Ui::Toast::Show(Tr(u"Plugins rescanned"_q, u"Список плагинов обновлён"_q));
				}
			}
		},
	});
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();
}

void BuildInstalledList(SectionBuilder &builder) {
	const auto controller = builder.controller();

	builder.addSubsectionTitle(Label(u"Installed plugins"_q, u"Установленные плагины"_q));
	builder.add([=](const WidgetContext &ctx) -> SectionBuilder::WidgetToAdd {
		auto list = object_ptr<Ui::VerticalLayout>(ctx.container);
		const auto raw = list.data();

		const auto rebuild = [=] {
			raw->clear();
			const auto hg = Hgpl::Controller();
			const auto plugins = hg ? hg->plugins() : std::vector<hgpl::PluginRecord>{};
			if (plugins.empty()) {
				Ui::AddDividerText(
					raw,
					Label(
						u"No plugins installed yet. Click \"Install plugin\" to add a .plugin or .zip bundle."_q,
						u"Плагины ещё не установлены. Нажмите «Установить плагин», чтобы добавить .plugin или .zip."_q));
			} else {
				for (const auto &record : plugins) {
					const auto id = record.meta.id;
					const auto titleText = QString::fromStdString(record.meta.name);
					QString statusText;
					if (record.state == hgpl::PluginState::Failed) {
						statusText = Tr(u"Blocked / Error"_q, u"Ошибка / Блок"_q);
					} else if (record.enabled) {
						statusText = Tr(u"On"_q, u"Вкл"_q);
					} else {
						statusText = Tr(u"Off"_q, u"Выкл"_q);
					}
					AddButtonWithLabel(
						raw,
						rpl::single(titleText),
						rpl::single(statusText),
						st::settingsButtonNoIcon
					)->setClickedCallback([=] {
						ShowPluginSettingsBox(controller, id);
					});
				}
			}
			if (raw->width() > 0) {
				raw->resizeToWidth(raw->width());
			}
		};

		rebuild();
		Hgpl::PluginsChanged() | rpl::on_next(rebuild, raw->lifetime());

		return { .widget = std::move(list) };
	});
	builder.addSkip();
}

const auto kMeta = BuildHelper({
	.id = AyuPlugins::Id(),
	.parentId = AyuMain::Id(),
	.title = u"Plugins"_q,
	.icon = &st::menuIconManage,
}, [](SectionBuilder &builder) {
	builder.addSkip();
	BuildSecuritySection(builder);
	BuildActionsSection(builder);
	BuildInstalledList(builder);
});

} // namespace

rpl::producer<QString> AyuPlugins::title() {
	return Label(u"Plugins"_q, u"Плагины"_q);
}

AyuPlugins::AyuPlugins(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuPlugins::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuPluginsId() {
	return AyuPlugins::Id();
}

} // namespace Settings
