/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Configuration loading: precedence CLI > env > file > defaults, validation. */
#define _GNU_SOURCE
#include "../src/app/config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: "); \
  printf(__VA_ARGS__); printf("\n"); } } while (0)

static void
write_file(const char *path, const char *text, mode_t mode)
{
  FILE *f = fopen(path, "w");

  fputs(text, f);
  fclose(f);
  chmod(path, mode);
}

int
main(void)
{
  ufr_cfg_t c;
  char err[256], warn[256];
  char path[] = "/tmp/ufr2lt-cfg-XXXXXX";
  int fd = mkstemp(path);
  const char *names[1] = { "ipp.port" }, *values[1] = { "2000" };

  close(fd);
  ufr_cfg_defaults(&c);
  CHECK(c.ipp_port == 1631 && !strcmp(c.ipp_listen, "localhost") && c.printer_port == 9100,
        "defaults (bind localhost, port 1631)");

  write_file(path,
             "[printer]\nname = \"My Canon\"   # comment\nhost = \"192.168.0.15\"\nport = 9100\n"
             "[ipp]\nlisten = \"127.0.0.1\"\nport = 1700\n"
             "[status]\nsnmp_community = \"secret\"\npoll_interval_s = 45\n"
             "[defaults]\nmedia = \"iso_a4_210x297mm\"\ncolor_mode = \"monochrome\"\nquality = \"high\"\n",
             0644);
  ufr_cfg_defaults(&c);
  CHECK(ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn)) == 0,
        "load failed: %s", err);
  CHECK(!strcmp(c.printer_name, "My Canon") && !strcmp(c.printer_host, "192.168.0.15"),
        "printer section");
  CHECK(c.ipp_port == 1700 && c.poll_interval_s == 45 && !strcmp(c.snmp_community, "secret"),
        "ipp/status sections");
  CHECK(!strcmp(c.def_media, "iso_a4_210x297mm") && !strcmp(c.def_color, "monochrome") &&
        !strcmp(c.def_quality, "high"), "defaults section");
  CHECK(warn[0] != 0, "world-readable config must produce a warning");
  printf("ok   file parsing, warning: %s\n", warn);

  chmod(path, 0640);          /* root:ufr2lt-ipp 0640 is what the package installs */
  ufr_cfg_defaults(&c);
  ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn));
  CHECK(warn[0] == 0, "0640 config must not warn");
  chmod(path, 0600);
  ufr_cfg_defaults(&c);
  ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn));
  CHECK(warn[0] == 0, "0600 config must not warn");

  setenv("UFR2LT_IPP_IPP_PORT", "1800", 1);
  ufr_cfg_defaults(&c);
  ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn));
  CHECK(c.ipp_port == 1800, "environment overrides file (%d)", c.ipp_port);
  ufr_cfg_defaults(&c);
  ufr_cfg_load(&c, path, 1, names, values, err, sizeof(err), warn, sizeof(warn));
  CHECK(c.ipp_port == 2000, "CLI overrides environment (%d)", c.ipp_port);
  unsetenv("UFR2LT_IPP_IPP_PORT");
  printf("ok   precedence CLI > env > file > defaults\n");

  write_file(path, "[ipp]\nport = 99999\n", 0600);
  ufr_cfg_defaults(&c);
  CHECK(ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn)) != 0 &&
        strstr(err, ":2:") && strstr(err, "ipp.port"), "bad port message: %s", err);
  write_file(path, "[defaults]\nquality = \"ultra\"\n", 0600);
  ufr_cfg_defaults(&c);
  CHECK(ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn)) != 0 &&
        strstr(err, "draft, normal or high"), "bad quality message: %s", err);
  write_file(path, "[nonsense]\nfoo = 1\n", 0600);
  ufr_cfg_defaults(&c);
  CHECK(ufr_cfg_load(&c, path, 0, NULL, NULL, err, sizeof(err), warn, sizeof(warn)) != 0 &&
        strstr(err, "unknown configuration key"), "unknown key message: %s", err);
  printf("ok   validation errors name file, line and key\n");

  /* the shipped sample must load cleanly and match the documented defaults */
  ufr_cfg_defaults(&c);
  CHECK(ufr_cfg_load(&c, "packaging/config.toml", 0, NULL, NULL, err, sizeof(err), NULL, 0) == 0,
        "sample config: %s", err);
  CHECK(c.printer_host[0] == 0 && c.ipp_port == 1631 &&
        !strcmp(c.ipp_listen, "localhost") && c.printer_port == 9100 && c.snmp_port == 161 &&
        c.max_queued_jobs == 25 && !strcmp(c.registration, "auto"), "sample config values");
  printf("ok   packaging/config.toml parses\n");

  unlink(path);
  if (failures)
  {
    printf("%d failure(s)\n", failures);
    return 1;
  }
  printf("config: all OK\n");
  return 0;
}
