"""GUI tests for the Enable logging / Show sensitive information controls."""

from __future__ import annotations

import asyncio
import json
import os
import time
from pathlib import Path

import aiohttp
import pytest

from mock_llm import MockLLM

from gui_process import GuiAppProcess
from windows.gui_driver import (
    add_keyword,
    click,
    get_debug_log_text,
    get_is_checked,
    get_is_enabled,
    get_log_text,
    save_profile,
    select_combo_item,
    set_api_key,
    set_enable_logging,
    set_show_sensitive,
    set_text,
)


OPENAI_PATH = "/v1/chat/completions"


def _chat_request(content: str) -> dict:
    return {
        "model": "mock-model",
        "messages": [{"role": "user", "content": content}],
    }


def _extract_assistant_content(response_json: dict) -> str:
    choices = response_json.get("choices", [])
    if not choices:
        return ""
    return choices[0].get("message", {}).get("content", "")


def _settings_path() -> Path:
    appdata = Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming"))
    return appdata / "AgentRedactor" / "settings.json"


async def _send_chat_request(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    content: str,
) -> dict:
    payload = _chat_request(content)
    async with client.post(f"{gui_app.proxy_url}{OPENAI_PATH}", json=payload) as resp:
        assert resp.status == 200
        response_json = await resp.json()
    return response_json


@pytest.mark.asyncio
async def test_gui_enable_logging_toggle(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    secret = "Project Chimera"
    add_keyword(secret, case_sensitive=False)
    save_profile()

    # Turn logging off; the Show sensitive checkbox becomes disabled.
    set_enable_logging(False)
    assert get_is_enabled("ShowSensitiveCheck") is False

    request_text = f"The plan is {secret}."
    response_json = await _send_chat_request(gui_app, client, request_text)
    assert mock_llm.last_request is not None
    assert _extract_assistant_content(response_json) == request_text

    # Turn logging back on; the sensitive checkbox is enabled again.
    set_enable_logging(True)
    assert get_is_enabled("ShowSensitiveCheck") is True

    response_json = await _send_chat_request(gui_app, client, request_text)
    assert mock_llm.last_request is not None
    assert _extract_assistant_content(response_json) == request_text


@pytest.mark.asyncio
async def test_gui_logging_api_key_not_leaked(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    distinctive_key = "sk-test-no-leak-98765"

    # Set a distinctive API key; logging on, sensitive off.
    set_api_key(distinctive_key)
    save_profile()
    set_enable_logging(True)

    await _send_chat_request(gui_app, client, "Check the logs for secrets.")

    log_text = get_log_text()
    debug_text = get_debug_log_text()
    # The Authorization header should be redacted in both log files.
    assert distinctive_key not in log_text
    assert distinctive_key not in debug_text
    assert "<REDACTED>" in log_text


@pytest.mark.asyncio
async def test_gui_sensitive_content_logged_when_enabled(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    secret = "Project Chimera"
    add_keyword(secret, case_sensitive=False)
    save_profile()
    set_enable_logging(True)
    set_show_sensitive(True)

    await _send_chat_request(gui_app, client, f"The plan is {secret}.")

    log_text = get_log_text()
    # Sensitive logging logs the raw text that was redacted.
    assert "[REDACTED: keyword]" in log_text
    assert secret in log_text


@pytest.mark.asyncio
async def test_gui_sensitive_content_not_logged_when_disabled(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    secret = "Project Chimera"
    add_keyword(secret, case_sensitive=False)
    save_profile()

    # Logging on, sensitive off (the default at app start).
    set_enable_logging(True)

    await _send_chat_request(gui_app, client, f"The plan is {secret}.")

    log_text = get_log_text()
    debug_text = get_debug_log_text()
    # Without sensitive mode, raw values and redaction details stay out of the logs.
    assert secret not in log_text
    assert "[REDACTED:" not in log_text
    assert secret not in debug_text
    assert "[REDACTED:" not in debug_text
    # The redacted body is still logged.
    assert "<<REDACTED_KEYWORD_0>>" in log_text


@pytest.mark.asyncio
async def test_gui_logging_disabled_writes_no_traffic(
    gui_app_logging_disabled: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    gui_app = gui_app_logging_disabled
    secret = "Project Chimera"
    add_keyword(secret, case_sensitive=False)
    save_profile()

    await _send_chat_request(gui_app, client, f"The plan is {secret}.")
    assert mock_llm.last_request is not None

    log_text = get_log_text()
    # With logging off, no traffic or redaction labels are written...
    assert "[Upstream]" not in log_text
    assert "<<REDACTED" not in log_text
    # ...but lifecycle lines still are.
    assert "Started proxy on port" in log_text
    # The debug traffic log gets nothing (or does not exist).
    debug_text = get_debug_log_text()
    assert "CLIENT_IN" not in debug_text
    assert "UPSTREAM_" not in debug_text


@pytest.mark.asyncio
async def test_gui_logging_metadata_only_client_boundaries(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    secret = "Project Chimera"
    add_keyword(secret, case_sensitive=False)
    save_profile()

    # Logging on, sensitive off (the default at app start).
    set_enable_logging(True)

    await _send_chat_request(gui_app, client, f"The plan is {secret}.")

    debug_text = get_debug_log_text()
    # Client-boundary lines are metadata-only: no raw client body, no final
    # unredacted response body.
    client_in_lines = [line for line in debug_text.splitlines() if "[CLIENT_IN]" in line]
    assert client_in_lines
    assert any("bytes (body omitted)" in line for line in client_in_lines)
    client_out_lines = [line for line in debug_text.splitlines() if "[CLIENT_OUT]" in line]
    assert client_out_lines
    assert any("bytes (body omitted)" in line for line in client_out_lines)
    assert secret not in debug_text
    # The redacted body is present at UPSTREAM_OUT.
    upstream_out = debug_text.partition("[UPSTREAM_OUT]")[2]
    assert upstream_out
    assert "<<REDACTED_KEYWORD_0>>" in upstream_out


@pytest.mark.asyncio
async def test_gui_sensitive_resets_on_restart(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    secret = "Project Chimera"
    add_keyword(secret, case_sensitive=False)
    save_profile()
    set_enable_logging(True)
    set_show_sensitive(True)

    await _send_chat_request(gui_app, client, f"The plan is {secret}.")
    assert secret in get_log_text()

    # Restart the app with the same settings; show-sensitive is session-only.
    gui_app.stop()
    gui_app.start()

    assert get_is_checked("ShowSensitiveCheck") is False

    # The previous log was rotated away at startup, so the current log file
    # only contains lines written after the restart.
    await _send_chat_request(gui_app, client, f"The plan is {secret} again.")
    log_text = get_log_text()
    assert secret not in log_text
    assert "[REDACTED:" not in log_text


@pytest.mark.asyncio
async def test_gui_enable_logging_persists_on_restart(
    gui_app_logging_disabled: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    gui_app = gui_app_logging_disabled

    # Enable logging through the UI and verify traffic is logged.
    set_enable_logging(True)

    await _send_chat_request(gui_app, client, "First request.")
    assert "[Upstream] Request" in get_log_text()

    # Restart the app; Enable logging is persisted.
    gui_app.stop()
    gui_app.start()

    await _send_chat_request(gui_app, client, "Second request.")
    assert "[Upstream] Request" in get_log_text()

    settings = json.loads(_settings_path().read_text(encoding="utf-8"))
    assert settings.get("logging_enabled") is True


@pytest.mark.asyncio
async def test_gui_verbose_setting_migrates(
    gui_app_legacy_verbose_logging: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    gui_app = gui_app_legacy_verbose_logging

    # The legacy verbose_logging: true setting enables traffic logging.
    await _send_chat_request(gui_app, client, "Migration check.")
    assert "[Upstream] Request" in get_log_text()

    settings = json.loads(_settings_path().read_text(encoding="utf-8"))
    assert settings.get("logging_enabled") is True
    assert "verbose_logging" not in settings


def _read_profiles_from_disk() -> list[dict]:
    path = _settings_path()
    if not path.exists():
        return []
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        return data.get("profiles", [])
    except (OSError, json.JSONDecodeError):
        return []


async def _wait_for_profile_prompt(custom_value: str, timeout: float = 15.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        profiles = _read_profiles_from_disk()
        if profiles and all(p.get("prompt_custom", "") == custom_value for p in profiles):
            return True
        await asyncio.sleep(0.5)
    return False


async def _wait_for_profile_prompt_enabled(enabled: bool, timeout: float = 15.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        profiles = _read_profiles_from_disk()
        if profiles and all(p.get("prompt_enabled") is enabled for p in profiles):
            return True
        await asyncio.sleep(0.5)
    return False


async def _wait_for_app_language(tag: str, timeout: float = 15.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        path = _settings_path()
        if path.exists():
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
                if data.get("app_language", "") == tag:
                    return True
            except (OSError, json.JSONDecodeError):
                pass
        await asyncio.sleep(0.25)
    return False


@pytest.mark.asyncio
async def test_gui_language_dropdown_switch_no_crash(gui_app: GuiAppProcess) -> None:
    """Selecting languages from the open Settings ComboBox dropdown must not crash WinUI."""
    click("SettingsButton")
    assert get_is_enabled("SettingsLanguageCombo") is True

    for tag, native_name in [
        ("de", "Deutsch"), ("fr", "Français"), ("es", "Español"),
        ("en", "English"), ("it", "Italiano"), ("en", "English"),
    ]:
        select_combo_item("SettingsLanguageCombo", native_name)
        assert gui_app.process is not None and gui_app.process.poll() is None, (
            f"GUI process exited right after selecting {tag} from ComboLanguage"
        )
        assert await _wait_for_app_language(tag), (
            f"app_language did not persist to {tag} after dropdown selection; "
            f"process poll={gui_app.process.poll() if gui_app.process else None}"
        )
        assert gui_app.process is not None and gui_app.process.poll() is None, (
            f"GUI process crashed during localization reload after {tag}"
        )
        await asyncio.sleep(0.4)

    click("SettingsBackButton")
    assert get_is_enabled("PromptSaveBtn") is True


@pytest.mark.asyncio
async def test_gui_settings_navigation_and_prompt_card(
    gui_app: GuiAppProcess,
    client: aiohttp.ClientSession,
    mock_llm: MockLLM,
) -> None:
    # Sidebar Settings link opens the Settings view in the same window.
    click("SettingsButton")
    assert get_is_enabled("SettingsLanguageCombo") is True
    assert get_is_checked("RequirePasswordCheck") is False

    # Logging controls live on Settings now and apply immediately.
    set_enable_logging(False)
    assert get_is_enabled("ShowSensitiveCheck") is False
    set_enable_logging(True)
    assert get_is_enabled("ShowSensitiveCheck") is True

    # Back returns to the profile page with the Prompt card at the bottom.
    click("SettingsBackButton")
    custom_prompt = "E2E custom prompt notice: copy placeholders exactly."
    set_text("PromptTextBox", custom_prompt)
    click("PromptSaveBtn")
    assert await _wait_for_profile_prompt(custom_prompt), (
        "settings.json did not persist the custom prompt from Prompt card Save"
    )

    response = await _send_chat_request(gui_app, client, "Hello there")
    assert response is not None
    assert mock_llm.last_request is not None
    sys_contents = [
        m.get("content", "") for m in mock_llm.last_request.get("messages", [])
        if m.get("role") == "system"
    ]
    assert any(custom_prompt in c for c in sys_contents), (
        f"custom prompt not injected into system field sent upstream: {sys_contents}"
    )

    # Reset to default clears prompt_custom and restores built-in default text.
    click("PromptResetBtn")
    click("PrimaryButton")
    assert await _wait_for_profile_prompt("")

    response = await _send_chat_request(gui_app, client, "Hello again")
    assert response is not None
    sys_contents = [
        m.get("content", "") for m in mock_llm.last_request.get("messages", [])
        if m.get("role") == "system"
    ]
    assert any("[Agent Redactor" in c and "privacy layer notice" in c for c in sys_contents)

    # Checkbox saves per-profile immediately on click without PromptSaveBtn.
    click("PromptEnableCheck")
    assert await _wait_for_profile_prompt_enabled(False), (
        "settings.json prompt_enabled did not turn false on checkbox click"
    )
    click("SettingsButton")
    click("SettingsBackButton")
    assert get_is_checked("PromptEnableCheck") is False, (
        "PromptEnableCheck reverted to enabled after Settings round-trip"
    )

    response = await _send_chat_request(gui_app, client, "Disabled check")
    assert response is not None
    sys_contents = [
        m.get("content", "") for m in mock_llm.last_request.get("messages", [])
        if m.get("role") == "system"
    ]
    assert not any("privacy layer notice" in c for c in sys_contents), (
        f"prompt still injected after disabling checkbox: {sys_contents}"
    )

    click("PromptEnableCheck")
    assert await _wait_for_profile_prompt_enabled(True)
    assert get_is_checked("PromptEnableCheck") is True
