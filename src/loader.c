// SPDX-License-Identifier: GPL-3.0-or-later

#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ps5/kernel.h>

#include "elfldr.h"
#include "pt.h"
#include "hook_args.h"
#include "syslang_log.h"

extern unsigned char shellui_hook_elf[];
extern unsigned int shellui_hook_elf_len;
extern int sceSystemServiceParamGetInt(int param_id, int *value);
extern int sceKernelSendNotificationRequest(int device, void *request, size_t size, int blocking);
extern int sceKernelDebugOutText(int channel, const char *text);

/* Return-to-home in the same way the PS button does.  The plain
 * sceSystemServiceNavigateToGoHome() import is ignored by ShellUI when called
 * from a payload process, so use the ShellUIUtil URI used by etaHEN instead. */
#define SHELL_UI_UTIL_MODULE "/system_ex/common_ex/lib/libSceShellUIUtil.sprx"
#define HOME_URI "pshomeui:navigateToHome?bootCondition=psButton"

typedef struct SceShellUIUtilLaunchByUriParam {
  unsigned int size;
  uint32_t userId;
} SceShellUIUtilLaunchByUriParam;

extern int sceKernelLoadStartModule(const char *path, size_t args,
                                    const void *argp, uint32_t flags,
                                    const void *pOpt, int *pRes);
extern int sceUserServiceInitialize(const void *opt);
extern int sceUserServiceGetForegroundUser(int *userId);
extern int sceUserServiceGetInitialUser(int *userId);
/* Tertiary fallback only; weak so older firmware still loads the payload. */
__attribute__((weak)) extern int sceSystemServiceNavigateToGoHome(void);

#ifndef LANGUAGE_ID
#define LANGUAGE_ID 11
#endif

/* Returning home right after a language change is racy: ChangeSystemLanguage
 * makes ShellUI reload, and during that window URI requests are swallowed.
 * Manual sends land while ShellUI is stable so a short burst was enough, but
 * autoload (especially as the first entry) runs while ShellUI is still coming
 * up. So keep re-sending the same idempotent "go home" URI over a longer
 * window, refreshing the foreground user each time (it may not be ready at
 * first). The first successful navigation is instant; later repeats are
 * harmless because the payload is already on the home screen. */
#ifndef HOME_DELAY_US
#define HOME_DELAY_US 500000
#endif
#ifndef HOME_RETRIES
#define HOME_RETRIES 12
#endif
#ifndef HOME_RETRY_INTERVAL_US
#define HOME_RETRY_INTERVAL_US 400000
#endif

#if LANGUAGE_ID < 0 || LANGUAGE_ID > 30
#error "LANGUAGE_ID must be in the 0-30 range"
#endif

#define SCE_SYSTEM_SERVICE_PARAM_ID_LANG 1
// #define LOG_PREFIX "[ps5-syslang-loader]"
#define NOTIFY_PREFIX "PS5 SysLang:"

typedef struct NotifyRequest {
  char reserved[45];
  char message[3075];
} NotifyRequest;

typedef struct LanguageText {
  const char *name;
  const char *already_fmt;
} LanguageText;

#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

static const LanguageText kLanguageTexts[] = {
    {"日本語", "すでに%sです"},
    {"English (United States)", "Already %s"},
    {"Français", "Déjà en %s"},
    {"Español", "Ya está en %s"},
    {"Deutsch", "Bereits %s"},
    {"Italiano", "Già %s"},
    {"Nederlands", "Al %s"},
    {"Português (Portugal)", "Já está em %s"},
    {"Русский", "Уже %s"},
    {"한국어", "이미 %s입니다"},
    {"繁體中文", "已經是%s"},
    {"简体中文", "已经是%s"},
    {"Suomi", "Jo %s"},
    {"Svenska", "Redan %s"},
    {"Dansk", "Allerede %s"},
    {"Norsk", "Allerede %s"},
    {"Polski", "Już %s"},
    {"Português (Brasil)", "Já está em %s"},
    {"English (United Kingdom)", "Already %s"},
    {"Türkçe", "Zaten %s"},
    {"Español (Latinoamérica)", "Ya está en %s"},
    {"العربية", "بالفعل %s"},
    {"Français (Canada)", "Déjà en %s"},
    {"Čeština", "Již %s"},
    {"Magyar", "Már %s"},
    {"Ελληνικά", "Ήδη %s"},
    {"Română", "Deja %s"},
    {"ไทย", "เป็น%sอยู่แล้ว"},
    {"Tiếng Việt", "Đã là %s"},
    {"Bahasa Indonesia", "Sudah %s"},
    {"Українська", "Вже %s"},
};

static int is_valid_language_id(int language_id);
/*
static void log_line(const char *fmt, ...)
{
  (void)fmt;
  char line[512];
  va_list ap;

  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);

  char output[sizeof(line) + sizeof(LOG_PREFIX) + 4];
  snprintf(output, sizeof(output), LOG_PREFIX " %s\n", line);
  sceKernelDebugOutText(0, output);
}
*/
static void notify(const char *fmt, ...)
{
  NotifyRequest request;
  char message[sizeof(request.message)];
  va_list ap;

  memset(&request, 0, sizeof(request));
  va_start(ap, fmt);
  vsnprintf(message, sizeof(message), fmt, ap);
  va_end(ap);

  snprintf(request.message, sizeof(request.message), NOTIFY_PREFIX " %s", message);
  sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

static int launch_home_uri(int (*launch_by_uri)(const char *,
                                                SceShellUIUtilLaunchByUriParam *),
                           const SceShellUIUtilLaunchByUriParam *param)
{
  return launch_by_uri(HOME_URI, (SceShellUIUtilLaunchByUriParam *)param);
}

static void return_to_home(void)
{
  usleep(HOME_DELAY_US);

  int module = sceKernelLoadStartModule(SHELL_UI_UTIL_MODULE, 0, NULL, 0, NULL, NULL);
  if (module >= 0) {
    int (*initialize)(void) = (int (*)(void))kernel_dynlib_dlsym(
        -1, (uint32_t)module, "sceShellUIUtilInitialize");
    int (*launch_by_uri)(const char *, SceShellUIUtilLaunchByUriParam *) =
        (int (*)(const char *, SceShellUIUtilLaunchByUriParam*))kernel_dynlib_dlsym(
        -1, (uint32_t)module, "sceShellUIUtilLaunchByUri");
    if (initialize && launch_by_uri) {
      (void)sceUserServiceInitialize(NULL);

      /* Do NOT stop on the first zero return. During ShellUI's language
       * reload the URI can be accepted (0) yet dropped, or the foreground
       * user can still be 0. Re-read the user and re-send over the whole
       * window so whichever retry lands after the reload completes wins. */
      for (int attempt = 0; attempt < HOME_RETRIES; ++attempt) {
        (void)initialize();

        SceShellUIUtilLaunchByUriParam param;
        memset(&param, 0, sizeof(param));
        param.size = sizeof(param);
        if (sceUserServiceGetForegroundUser((int *)&param.userId) ||
            param.userId == 0 || param.userId == (uint32_t)-1) {
          (void)sceUserServiceGetInitialUser((int *)&param.userId);
        }
        (void)launch_home_uri(launch_by_uri, &param);
        usleep(HOME_RETRY_INTERVAL_US);
      }
      return;
    }
  }

  if (sceSystemServiceNavigateToGoHome) {
    (void)sceSystemServiceNavigateToGoHome();
    return;
  }
  notify("切换完成，请按 PS 键返回主页");
}

static const char *language_name_from_id(int language_id)
{
  if (!is_valid_language_id(language_id)) {
    return "Unknown";
  }

  return kLanguageTexts[language_id].name;
}

static const char *already_format_from_id(int language_id)
{
  if (!is_valid_language_id(language_id)) {
    return NULL;
  }

  return kLanguageTexts[language_id].already_fmt;
}

static void notify_already_language(int language_id)
{
  const char *fmt = already_format_from_id(language_id);
  if (!fmt) {
    notify("invalid language_id");
    return;
  }

  notify(fmt, language_name_from_id(language_id));
}

static int is_valid_language_id(int language_id)
{
  return language_id >= 0 && language_id < (int)ARRAY_SIZE(kLanguageTexts);
}

int main(void)
{
  setvbuf(stdout, NULL, _IONBF, 0);
  int language_id = LANGUAGE_ID;
  int current_language_id = -1;

  if (sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG,
                                  &current_language_id) == 0) {
    if (current_language_id == language_id) {
      notify_already_language(language_id);
      return_to_home();
      return 0;
    }

    // log_line("current language=%d target=%d", current_language_id, language_id);
  }// else {
    // log_line("failed to query current language via sceSystemServiceParamGetInt(%d); continuing", SCE_SYSTEM_SERVICE_PARAM_ID_LANG);
  //}

  if (elfldr_sanity_check(shellui_hook_elf, shellui_hook_elf_len)) {
    notify("embedded hook ELF is invalid");
    return 1;
  }

  // log_line("finding SceShellUI");

  pid_t pid = elfldr_find_pid("SceShellUI");
  if (pid < 0) {
    notify("SceShellUI not found");
    return 1;
  }

  struct syslang_hook_args hook_args = {0};
  if (elfldr_resolve_language_args(pid, &hook_args)) {
    notify("could not resolve ShellUI language hook exports");
    return 1;
  }
  SYSLANG_LOG("[ps5-syslang-loader] attaching pid=%d target=%d\n", pid, language_id);
  if (pt_attach_event_wait(pid, 5000)) {
    notify("could not acquire a verified ShellUI wait site");
    return 1;
  }
  SYSLANG_LOG("[ps5-syslang-loader] attached pid=%d\n", pid);

  // log_line("injecting hook ELF into pid=%d", pid);

  struct elfldr_injection injection = {0};
  if (elfldr_exec_preserved(pid, shellui_hook_elf, &hook_args, &injection)) {
    notify("preserved injection failed");
    return 1;
  }

  int status = -1;
  for (int i = 0; i < 100 && status == -1; ++i) {
    if (kernel_proc_copyout(pid, injection.status_addr, &status, sizeof(status))) {
      notify("failed to read hook completion status");
      return 1;
    }
    if (status == -1) {
      usleep(50000);
    }
  }
  SYSLANG_LOG("[ps5-syslang-loader] pid=%d target=%d hook_result=%#x\n",
         pid, language_id, status);
  /* Managed exceptions also return normally and must release their mappings.
   * A timeout leaves memory intact because the hook may still be using it. */
  if (status != -1 && elfldr_cleanup_preserved(pid, &injection)) {
    notify("language hook returned, but resource cleanup failed");
    return 1;
  }
  if (status != 0) {
    notify("hook failed or timed out (%#x)", status);
    return 1;
  }

  // log_line("injected; language switch hook is active");
  return_to_home();
  return 0;
}
