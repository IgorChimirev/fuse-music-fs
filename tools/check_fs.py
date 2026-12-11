#!/usr/bin/env python3
"""Linux integration checks for musicfs, excluding virtual result.wav and samples/."""
import argparse
import array
import errno
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
import traceback
import wave

ROOT = STORAGE = WORK = None
PASSED = 0
NOTES = b"1 C4 4\n1 E4 4\n1 G4 4\n5 D4 4\n9 E4 4\n13 C4 4\n"
PROJECT_FILES = {
    "bpm", "repeat", "volume", "control", "status",
    "drums", "melody", "effects",
}
DEFAULTS = {
    "bpm": b"120\n", "repeat": b"4\n", "volume": b"80\n",
    "drums/kick": b"................\n",
    "drums/snare": b"................\n",
    "drums/hihat": b"................\n",
    "melody/instrument": b"piano\n", "melody/notes": b"",
    "melody/volume": b"100\n", "melody/pan": b"0\n",
    "melody/filter": b"off\n", "melody/cutoff_hz": b"20000\n",
    "effects/reverb": b"0\n", "effects/chorus": b"0\n",
}


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def eq(actual, expected, message):
    require(actual == expected, f"{message}: получено {actual!r}, ожидалось {expected!r}")


def check(label, fn):
    global PASSED
    print(f"Проверка: {label}", flush=True)
    fn()
    PASSED += 1
    print(f"[OK] {label}", flush=True)


def path(project, relative=""):
    return ROOT / project / relative


def write_all(fd, data):
    view = memoryview(data)
    while view:
        count = os.write(fd, view)
        require(count > 0, "write вернул 0 при непустых данных")
        view = view[count:]


def put(target, data):
    fd = os.open(target, os.O_WRONLY | os.O_TRUNC)
    try:
        write_all(fd, data)
    finally:
        # close вызывается явно: именно здесь FUSE может вернуть ошибку flush.
        os.close(fd)


def get(target):
    return Path(target).read_bytes()


def must_fail(fn, errors, message):
    try:
        fn()
    except OSError as exc:
        require(exc.errno in errors,
                f"{message}: errno={exc.errno}, ожидалось {sorted(errors)}")
        return
    raise AssertionError(f"{message}: операция неожиданно завершилась успешно")


def denied_open(target, flags, errors):
    def attempt():
        fd = os.open(target, flags)
        os.close(fd)
    must_fail(attempt, errors, f"запрет открытия {target.name}")


def reject_value(target, data):
    before = get(target)
    must_fail(lambda: put(target, data), {errno.EINVAL}, f"отклонение {data!r} для {target}")
    eq(get(target), before, f"ошибочная запись повредила {target}")


def status(project):
    result = {}
    for row in get(path(project, "status")).decode().splitlines():
        key, separator, value = row.partition(":")
        require(bool(separator), f"неверная строка status: {row!r}")
        result[key] = value.strip()
    for key in ("state", "revision", "playing_revision", "exported_revision",
                "changes_pending", "export", "progress", "last_error"):
        require(key in result, f"нет поля {key} в status")
    return result


def command(project, text):
    put(path(project, "control"), (text + "\n").encode())


def wait_state(project, state, timeout=60):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = status(project)
        if last["state"] == state:
            return last
        time.sleep(0.03)
    raise AssertionError(f"не дождались {project}: state={state}; последний status={last}")


def digest(target):
    h = hashlib.sha256()
    with open(target, "rb") as file:
        for block in iter(lambda: file.read(65536), b""):
            h.update(block)
    return h.hexdigest()


def validate_wav(project, frames):
    target = STORAGE / "exports" / (project + ".wav")
    require(target.is_file(), f"нет физического экспорта {target}")
    nonzero = False
    with wave.open(str(target), "rb") as audio:
        eq(audio.getnchannels(), 2, "каналы WAV")
        eq(audio.getsampwidth(), 2, "разрядность WAV")
        eq(audio.getframerate(), 44100, "частота WAV")
        eq(audio.getnframes(), frames, "длительность WAV")
        while True:
            block = audio.readframes(8192)
            if not block:
                break
            samples = array.array("h")
            samples.frombytes(block)
            nonzero = nonzero or any(value != 0 for value in samples)
    require(nonzero, "экспорт содержит только нулевые аудиоданные")
    return target


def core_checks():
    a, b = "check_a", "check_b"

    def creation():
        eq(set(os.listdir(ROOT)), set(), "изолированное хранилище должно быть пустым")
        os.mkdir(path(a))
        os.mkdir(path(b))
        eq(set(os.listdir(ROOT)), {a, b}, "новые проекты в корне")
        must_fail(lambda: os.mkdir(path(a)), {errno.EEXIST}, "повторный mkdir")
        must_fail(lambda: os.mkdir(path(a, "extra")), {errno.EPERM}, "вложенный mkdir")
        must_fail(lambda: os.mkdir(ROOT / ("a" * 128)), {errno.EINVAL}, "слишком длинное имя")
        for project in (a, b):
            eq(set(os.listdir(path(project))), PROJECT_FILES, "дерево проекта")
            for name, value in DEFAULTS.items():
                eq(get(path(project, name)), value, f"начальное значение {project}/{name}")
        eq(set(os.listdir(path(a, "drums"))), {"kick", "snare", "hihat"}, "drums")
        eq(set(os.listdir(path(a, "melody"))),
           {"instrument", "notes", "volume", "pan", "filter", "cutoff_hz"}, "melody")
        eq(set(os.listdir(path(a, "effects"))), {"reverb", "chorus"}, "effects")
    check("mkdir, повторное создание и полное дерево двух проектов", creation)

    def metadata():
        eq(os.stat(ROOT).st_ino, 1, "inode корня")
        inodes = set()
        for project in (a, b):
            targets = [path(project)] + [path(project, n) for n in DEFAULTS]
            targets += [path(project, n) for n in ("drums", "melody", "effects", "status", "control")]
            for target in targets:
                attrs = os.stat(target)
                require(attrs.st_ino > 0 and attrs.st_ino not in inodes,
                        f"повторяющийся/нулевой inode: {target}")
                inodes.add(attrs.st_ino)
                eq(os.stat(target).st_ino, attrs.st_ino, "стабильность inode")
                eq(attrs.st_uid, os.getuid(), "UID")
                eq(attrs.st_gid, os.getgid(), "GID")
                directory = target == path(project) or target.name in {"drums", "melody", "effects"}
                require(stat.S_ISDIR(attrs.st_mode) if directory else stat.S_ISREG(attrs.st_mode),
                        f"неверный тип {target}")
                permissions = 0o755 if directory else (0o444 if target.name == "status" else
                              0o200 if target.name == "control" else 0o644)
                eq(stat.S_IMODE(attrs.st_mode), permissions, f"права {target}")
                if not directory:
                    eq(attrs.st_nlink, 1, f"st_nlink {target}")
                    if target.name == "control":
                        eq(attrs.st_size, 0, "размер control")
                    else:
                        eq(attrs.st_size, len(get(target)), f"размер {target}")
            project_inode = os.stat(path(project)).st_ino
            for name in ("drums", "melody", "effects"):
                eq(os.stat(path(project, name) / "..").st_ino, project_inode, "переход ..")
                eq(os.stat(path(project, name) / ".").st_ino,
                   os.stat(path(project, name)).st_ino, "переход .")
        old = Path.cwd()
        try:
            os.chdir(path(a, "melody"))
            eq(Path.cwd(), path(a, "melody"), "cd в melody")
            os.chdir("..")
            eq(Path.cwd(), path(a), "cd ..")
        finally:
            os.chdir(old)
    check("типы, права, размеры, уникальные inode и переходы по каталогам", metadata)

    def valid_settings():
        cases = {
            "bpm": [b"30\n", b"300\n", b"120\n"],
            "repeat": [b"1\n", b"256\n", b"4\n"],
            "volume": [b"0\n", b"100\n", b"65\n"],
            "melody/volume": [b"0\n", b"100\n", b"75\n"],
            "melody/pan": [b"-100\n", b"100\n", b"0\n"],
            "melody/cutoff_hz": [b"20\n", b"20000\n", b"6000\n"],
            "effects/reverb": [b"0\n", b"100\n", b"20\n"],
            "effects/chorus": [b"0\n", b"100\n", b"10\n"],
            "melody/instrument": [b"piano\n", b"guitar\n", b"bass\n", b"synth\n", b"piano\n"],
            "melody/filter": [b"off\n", b"lowpass\n", b"off\n"],
            "drums/kick": [b"xx.x..x.x..x.x.x\n"],
            "drums/snare": [b"....x.......x...\n"],
            "drums/hihat": [b"x.x.x.x.x.x.x.x.\n"],
            "melody/notes": [NOTES],
        }
        for name, values in cases.items():
            for value in values:
                put(path(a, name), value)
                eq(get(path(a, name)), value, f"чтение после записи {name}")
                eq(os.stat(path(a, name)).st_size, len(value), f"новый размер {name}")
        for name, value in DEFAULTS.items():
            eq(get(path(b, name)), value, f"изменение check_a повредило check_b/{name}")
        eq(get(path(a, "volume")), b"65\n", "громкости проекта и мелодии перепутаны")
        eq(get(path(a, "melody/volume")), b"75\n", "громкость мелодии")
    check("все настройки, границы диапазонов и независимость проектов", valid_settings)

    def invalid_settings():
        cases = {
            "bpm": [b"29\n", b"301\n", b"hello\n", b"120\x00\n"],
            "repeat": [b"0\n", b"257\n"],
            "volume": [b"-1\n", b"101\n", b"200\n"],
            "melody/volume": [b"-1\n", b"101\n"],
            "melody/pan": [b"-101\n", b"101\n"],
            "melody/cutoff_hz": [b"19\n", b"20001\n"],
            "effects/reverb": [b"-1\n", b"101\n"],
            "effects/chorus": [b"-1\n", b"101\n"],
            "melody/instrument": [b"violin\n"],
            "melody/filter": [b"highpass\n"],
            "drums/kick": [b"x" * 15, b"x" * 17, b"xxxxxxxxxxxxxxxz\n"],
            "melody/notes": [b"0 C4 1\n", b"17 C4 1\n", b"1 C4 0\n",
                             b"16 C4 2\n", b"1 H4 1\n", b"1 C4\n",
                             b"1 C4 4\n2 C4 4\n"],
        }
        for name, values in cases.items():
            for value in values:
                reject_value(path(a, name), value)
        command(a, "stop")
        must_fail(lambda: command(a, "unknown_command"), {errno.EINVAL}, "неизвестная команда")
        eq(status(a)["state"], "stopped", "ошибочная команда запустила музыку")
    check("ошибки значений и сохранение предыдущих корректных данных", invalid_settings)

    def access_errors():
        denied_open(path(a, "status"), os.O_WRONLY | os.O_TRUNC, {errno.EACCES})
        denied_open(path(a, "status"), os.O_RDWR, {errno.EACCES})
        denied_open(path(a, "control"), os.O_RDONLY, {errno.EACCES})
        denied_open(path(a, "control"), os.O_RDWR, {errno.EACCES})
        must_fail(lambda: os.stat(path(a, "missing")), {errno.ENOENT}, "неизвестное имя")
        must_fail(lambda: os.stat(path(a, "bpm/child")), {errno.ENOTDIR}, "путь через обычный файл")
        denied_open(path(a, "drums"), os.O_WRONLY, {errno.EISDIR})
        must_fail(lambda: os.truncate(path(a, "bpm"), 2), {errno.EINVAL}, "неподдерживаемая длина")
        must_fail(lambda: os.chmod(path(a, "bpm"), 0o600),
                  {errno.EOPNOTSUPP, errno.ENOSYS}, "неподдерживаемый chmod")
    check("права status/control, ENOENT, ENOTDIR и неподдерживаемые операции", access_errors)

    def partial_reads():
        put(path(a, "bpm"), b"120\n")
        fd = os.open(path(a, "bpm"), os.O_RDONLY)
        try:
            eq(os.pread(fd, 2, 0), b"12", "первые два байта")
            eq(os.pread(fd, 99, 2), b"0\n", "чтение остатка")
            eq(os.pread(fd, 99, 4), b"", "EOF")
            eq(os.pread(fd, 99, 1000), b"", "чтение за EOF")
            eq(os.pread(fd, 0, 0), b"", "чтение нуля байтов")
        finally:
            os.close(fd)
    check("read с разными size/offset и EOF", partial_reads)

    def buffered_writes():
        put(path(a, "bpm"), b"120\n")
        fd = os.open(path(a, "bpm"), os.O_RDWR | os.O_TRUNC)
        try:
            eq(os.write(fd, b"1"), 1, "первый write")
            eq(os.write(fd, b"40\n"), 3, "второй write")
            eq(os.pread(fd, 20, 0), b"140\n", "чтение собственного буфера")
            eq(get(path(a, "bpm")), b"120\n", "отдельное открытие до flush")
            eq(os.write(fd, b""), 0, "нулевой write")
        finally:
            os.close(fd)
        eq(get(path(a, "bpm")), b"140\n", "применение после close")
        fd = os.open(path(a, "bpm"), os.O_RDWR | os.O_TRUNC)
        try:
            write_all(fd, b"140\n")
            eq(os.pwrite(fd, b"2", 0), 1, "перезапись байта")
            eq(os.pread(fd, 20, 0), b"240\n", "длина после перезаписи")
        finally:
            os.close(fd)
        eq(get(path(a, "bpm")), b"240\n", "применение перезаписанного буфера")
        put(path(a, "bpm"), b"90\n")
        eq(get(path(a, "bpm")), b"90\n", "замена длинного значения коротким")
        eq(os.stat(path(a, "bpm")).st_size, 3, "размер после короткой записи")
        before = get(path(a, "bpm"))
        fd = os.open(path(a, "bpm"), os.O_RDWR | os.O_TRUNC)
        try:
            write_all(fd, b"1")
            eq(os.pwrite(fd, b"0\n", 2), 2, "запись с промежутком")
            eq(os.pread(fd, 20, 0), b"1\x000\n", "обнуление промежутка")
        except BaseException:
            try:
                os.close(fd)
            except OSError:
                pass
            raise
        must_fail(lambda: os.close(fd), {errno.EINVAL}, "отклонение встроенного NUL при flush")
        eq(get(path(a, "bpm")), before, "неверный буфер повредил бэкенд")
    check("write частями, свой буфер, перезапись, короткое значение и промежуток", buffered_writes)

    def notes_and_shell():
        put(path(a, "melody/notes"), b"1 C4 4\n5 C4 4\n")
        eq(get(path(a, "melody/notes")), b"1 C4 4\n5 C4 4\n", "последовательные одинаковые ноты")
        put(path(a, "melody/notes"), b"\n")
        eq(get(path(a, "melody/notes")), b"", "очистка нот пустой строкой")
        put(path(a, "melody/notes"), NOTES)
        subprocess.run(["sh", "-c", 'printf "150\\n" > "$1"; cat "$1"',
                        "sh", str(path(a, "bpm"))], check=True, stdout=subprocess.PIPE)
        eq(get(path(a, "bpm")), b"150\n", "printf через shell")
        subprocess.run(["sh", "-c", 'echo 140 > "$1"', "sh", str(path(a, "bpm"))], check=True)
        eq(get(path(a, "bpm")), b"140\n", "echo через shell")
    check("аккорды, очистка нот, echo и printf", notes_and_shell)

    def playback():
        put(path(a, "bpm"), b"120\n")
        revision = status(a)["revision"]
        command(a, "play")
        wait_state(a, "playing")
        time.sleep(1)
        current = status(a)
        eq(current["state"], "playing", "аудиодвижок остановился с ошибкой")
        eq(current["last_error"], "OK", "ошибка аудиодвижка")
        eq(current["playing_revision"], revision, "версия воспроизведения")
        command(a, "play")
        eq(status(a)["playing_revision"], revision, "повторный play изменил версию")
        must_fail(lambda: command(b, "play"), {errno.EBUSY}, "второй одновременно играющий проект")
        must_fail(lambda: command(a, "export"), {errno.EBUSY}, "экспорт при воспроизведении")
        put(path(a, "bpm"), b"150\n")
        current = status(a)
        eq(current["state"], "playing", "редактирование остановило play")
        eq(current["playing_revision"], revision, "изменился играющий снимок")
        eq(current["changes_pending"], "yes", "не отмечены отложенные изменения")
        eq(get(path(a, "bpm")), b"150\n", "новое редактируемое значение")
        command(a, "stop")
        wait_state(a, "stopped")
        command(a, "play")
        time.sleep(0.5)
        current = wait_state(a, "playing")
        eq(current["playing_revision"], current["revision"], "новый play использовал старую версию")
        eq(current["changes_pending"], "no", "не сброшен changes_pending")
        command(a, "stop")
        command(a, "stop")
        eq(status(a)["state"], "stopped", "повторный stop")
    check("play/stop, повторные команды, BUSY и изменения во время play", playback)

    def exports():
        put(path(a, "bpm"), b"120\n")
        put(path(a, "repeat"), b"32\n")
        fd = os.open(path(a, "control"), os.O_WRONLY | os.O_TRUNC)
        duplicate = os.dup(fd)
        try:
            write_all(fd, b"export\n")
            os.close(fd)
            fd = None
            # Проверка BUSY должна быть наблюдаемой; слишком быстрый экспорт
            # не считается доказательством работы этой ветки.
            eq(status(a)["state"], "exporting",
               "экспорт успел завершиться до проверки BUSY; этот тест не подтверждён")
            before = get(path(a, "bpm"))
            must_fail(lambda: put(path(a, "bpm"), b"130\n"), {errno.EBUSY}, "запись при экспорте")
            eq(get(path(a, "bpm")), before, "BUSY-запись повредила значение")
            must_fail(lambda: command(b, "play"), {errno.EBUSY}, "play при экспорте")
            must_fail(lambda: command(a, "export"), {errno.EBUSY}, "второй экспорт")
            require("status" in os.listdir(path(a)), "ls не работает при экспорте")
            ready = wait_state(a, "stopped", 120)
            eq(ready["export"], "ready", "готовность экспорта")
            eq(ready["last_error"], "OK", "ошибка экспорта")
            eq(ready["exported_revision"], ready["revision"], "версия экспорта")
            require(float(ready["progress"]) == 1.0, "неполный прогресс экспорта")
            wav_a = validate_wav(a, 2822400)  # 32 такта * 2 секунды * 44100.
            previous_stat = wav_a.stat()
            os.close(duplicate)
            duplicate = None
            time.sleep(0.5)
            eq(status(a)["state"], "stopped", "повторный flush повторно запустил export")
            eq((wav_a.stat().st_ino, wav_a.stat().st_mtime_ns),
               (previous_stat.st_ino, previous_stat.st_mtime_ns),
               "закрытие dup повторно заменило WAV")
        finally:
            for opened in (fd, duplicate):
                if opened is not None:
                    try:
                        os.close(opened)
                    except OSError:
                        pass

        # Создаём результат второго проекта, затем заменяем первый.
        put(path(b, "melody/notes"), b"1 A3 4\n5 C4 4\n9 E4 4\n13 A3 4\n")
        put(path(b, "repeat"), b"1\n")
        command(b, "export")
        eq(wait_state(b, "stopped", 120)["export"], "ready", "экспорт второго проекта")
        wav_b = validate_wav(b, 88200)
        hash_b = digest(wav_b)
        old_fd = os.open(wav_a, os.O_RDONLY)
        old_hash = digest(wav_a)
        try:
            put(path(a, "bpm"), b"200\n")
            put(path(a, "repeat"), b"2\n")
            eq(status(a)["export"], "stale", "старый экспорт не помечен stale")
            eq(digest(wav_a), old_hash, "редактирование удалило старый WAV")
            command(a, "export")
            ready = wait_state(a, "stopped", 120)
            eq(ready["export"], "ready", "повторный экспорт")
            eq(ready["exported_revision"], ready["revision"], "версия нового экспорта")
            validate_wav(a, 105840)  # 2 такта * 1.2 секунды * 44100.
            require(digest(wav_a) != old_hash, "экспорт не заменил предыдущую версию")
            old = hashlib.sha256()
            while True:
                block = os.read(old_fd, 65536)
                if not block:
                    break
                old.update(block)
            eq(old.hexdigest(), old_hash, "замена WAV повредила уже открытый старый файл")
            eq(digest(wav_b), hash_b, "экспорт check_a повредил экспорт check_b")
        finally:
            os.close(old_fd)
    check("экспорт, BUSY, повторный flush через dup, WAV и два результата", exports)

    manifest = {"files": {}, "status": {}, "exports": {}}
    for project in (a, b):
        manifest["files"][project] = {
            name: get(path(project, name)).decode() for name in DEFAULTS
        }
        manifest["status"][project] = {
            key: status(project)[key] for key in ("revision", "exported_revision")
        }
        manifest["exports"][project] = digest(STORAGE / "exports" / (project + ".wav"))
    (WORK / "expected.json").write_text(json.dumps(manifest, indent=2))


def persistence_checks():
    manifest = json.loads((WORK / "expected.json").read_text())
    def verify():
        eq(set(os.listdir(ROOT)), {"check_a", "check_b"}, "проекты после перезапуска")
        for project, files in manifest["files"].items():
            for name, value in files.items():
                eq(get(path(project, name)).decode(), value, f"восстановление {project}/{name}")
            current = status(project)
            eq(current["state"], "stopped", "состояние после перезапуска")
            eq(current["export"], "ready", "восстановление экспорта")
            eq(current["last_error"], "OK", "ошибка после загрузки")
            for key, value in manifest["status"][project].items():
                eq(current[key], value, f"восстановление {key}")
            eq(digest(STORAGE / "exports" / (project + ".wav")),
               manifest["exports"][project], "WAV изменился после перезапуска")
    check("проекты, все настройки, ноты и экспорты после перезапуска ФС", verify)


def mounted(target):
    return subprocess.run(["mountpoint", "-q", str(target)], timeout=5).returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("repository", nargs="?", default=str(Path.home() / "fuse-lab"))
    parser.add_argument("--worker", choices=("core", "persistence"), help=argparse.SUPPRESS)
    parser.add_argument("--mount", help=argparse.SUPPRESS)
    parser.add_argument("--storage", help=argparse.SUPPRESS)
    parser.add_argument("--work", help=argparse.SUPPRESS)
    args = parser.parse_args()
    global ROOT, STORAGE, WORK
    if args.worker:
        ROOT, STORAGE, WORK = Path(args.mount), Path(args.storage), Path(args.work)
        (core_checks if args.worker == "core" else persistence_checks)()
        print(f"Групп проверок пройдено в этой фазе: {PASSED}", flush=True)
        return
    require(sys.platform.startswith("linux"), "запусти скрипт на Linux, не на Mac")
    require(os.geteuid() != 0, "запусти обычным пользователем igor, без sudo")
    for program in ("cmake", "ctest", "mountpoint", "fusermount3"):
        require(shutil.which(program), f"не найдена команда {program}")
    repo = Path(args.repository).expanduser().resolve()
    require((repo / "CMakeLists.txt").is_file(), f"не найден проект: {repo}")
    require(not mounted(repo / "mnt"),
            "сначала выйди из mnt во всех терминалах и останови основную ФС через Ctrl+C")
    os.chdir(repo)
    WORK = Path(tempfile.mkdtemp(prefix="musicfs-check-"))
    ROOT = WORK / "mnt"
    xdg = WORK / "data"
    STORAGE = xdg / "musicfs"
    ROOT.mkdir()
    xdg.mkdir()
    env = os.environ.copy()
    env["XDG_DATA_HOME"] = str(xdg)
    process = None
    log = None
    run_number = 0
    print(f"Каталог проверки и отчётов: {WORK}", flush=True)

    def start_fs():
        nonlocal process, log, run_number
        run_number += 1
        log = open(WORK / f"musicfs-{run_number}.log", "wb")
        process = subprocess.Popen(
            [str(repo / "build/musicfs"), "-o", "default_permissions", str(ROOT)],
            cwd=repo, env=env, stdout=log, stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise AssertionError(f"musicfs завершился с кодом {process.returncode}")
            if mounted(ROOT):
                require(STORAGE.is_dir(),
                        "бэкенд не использует временный XDG_DATA_HOME; тест остановлен до записи проектов")
                return
            time.sleep(0.1)
        raise TimeoutError("ФС не смонтировалась за 30 секунд")

    def stop_fs():
        nonlocal process, log
        exit_code = 0
        if process is not None:
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
            try:
                exit_code = process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
                raise AssertionError("musicfs не завершился по SIGTERM за 15 секунд")
            finally:
                process = None
        if mounted(ROOT):
            subprocess.run(["fusermount3", "-u", str(ROOT)], timeout=10, check=False)
            raise AssertionError("после завершения musicfs точка монтирования осталась подключённой")
        if log:
            log.close()
            log = None
        eq(exit_code, 0, "код завершения musicfs")

    try:
        print("\n=== Сборка и штатные тесты бэкенда ===", flush=True)
        subprocess.run(["cmake", "-S", str(repo), "-B", str(repo / "build"), "-DBUILD_TESTING=ON"],
                       check=True, timeout=120)
        subprocess.run(["cmake", "--build", str(repo / "build"), "-j2"], check=True, timeout=600)
        registered = subprocess.run(["ctest", "--test-dir", str(repo / "build"), "-N"],
                                    capture_output=True, text=True, check=True, timeout=30)
        print(registered.stdout, end="", flush=True)
        require("Total Tests: 0" not in registered.stdout, "в CTest не зарегистрированы тесты")
        subprocess.run(["ctest", "--test-dir", str(repo / "build"), "--output-on-failure"],
                       check=True, timeout=900, env=env)
        print("\n=== Проверка настоящей смонтированной ФС ===", flush=True)
        start_fs()
        base = [sys.executable, str(Path(__file__).resolve()), str(repo),
                "--mount", str(ROOT), "--storage", str(STORAGE), "--work", str(WORK)]
        subprocess.run(base + ["--worker", "core"], check=True, timeout=300)
        stop_fs()
        print("[OK] завершение по сигналу и размонтирование", flush=True)
        print("\n=== Повторный запуск и проверка сохранённых данных ===", flush=True)
        start_fs()
        subprocess.run(base + ["--worker", "persistence"], check=True, timeout=90)
        stop_fs()
        print("[OK] повторное завершение и размонтирование", flush=True)
        result = (
            "АВТОМАТИЧЕСКИЕ ПРОВЕРКИ СОГЛАСОВАННОГО ОБЪЁМА ПРОЙДЕНЫ.\n"
            "Виртуальные result.wav и samples/ не проверялись и не требуются этим скриптом.\n"
            "Звуковой сигнал проверен по WAV; качество звучания и физический выход на слух не проверены.\n"
            "Это интерфейс настроек с применением при flush, а не произвольное POSIX-хранилище.\n"
        )
        (WORK / "RESULT.txt").write_text(result)
        print("\n" + result, flush=True)
    finally:
        try:
            stop_fs()
        finally:
            if log:
                log.close()
            print(f"Логи и тестовые данные оставлены в {WORK}", flush=True)
            for log_path in sorted(WORK.glob("musicfs-*.log")):
                if not (WORK / "RESULT.txt").exists():
                    print(f"\nПоследние строки {log_path}:", file=sys.stderr)
                    print("\n".join(log_path.read_text(errors="replace").splitlines()[-35:]), file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nПроверка прервана пользователем.", file=sys.stderr)
        sys.exit(130)
    except Exception:
        print("\nПРОВЕРКА НЕ ПРОЙДЕНА. Нужен разбор ошибки ниже.", file=sys.stderr)
        traceback.print_exc()
        sys.exit(1)
