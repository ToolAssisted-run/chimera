#!/usr/bin/env python3
"""What changed since the last nightly, for a release page: Chimera's own
(release.yml) and every core's (publish-core.sh; issue 357). Run inside the
repository's checkout, with its history and tags:

    release-changes.py --repo <owner/name> --since <tag> --to <commit>

prints a Markdown section about every commit after <tag> up to <commit>,
merges left out. A commit whose body opens with the two lines AGENTS.md
describes (issue 822)

    For TASers: <one or two plain sentences: what changes for a TASer, and why>
    Impact: <Update now | Worth updating | Minor | Internal>

is listed by its sentence under its level, most important first; Internal
ones are listed by title only; a commit without both lines goes in a last
group, "Not described", by its title. Chimera's issues named as
"chimera#352" or "chimera #26" are linked to Chimera's issues: on a core's
release page GitHub links only "#352", and that would be the core's own
issue 352. It prints nothing and exits 1 when the history cannot be read
(a shallow clone, a tag that is not there).

    release-changes.py --self-test

checks the formatting, and runs the script on a small git repository it makes
for the purpose."""
import os
import re
import subprocess
import sys
import tempfile

CHIMERA = "https://github.com/ToolAssisted-run/chimera/issues/"
# "chimera#352", "chimera #26", "Chimera#7": an issue of Chimera's, as the
# cores' commit subjects name them
ISSUE = re.compile(r"\b[Cc]himera ?#(\d+)\b")
# the longest list of titles shown in one group before a link to the rest
MOST = 50

# The four levels, most important first, each with what it means to a TASer.
# AGENTS.md says the same; change them together.
LEVELS = [
    ("Update now", "A movie may desync or fail to replay, work may be lost, "
                   "or Chimera or a core crashes without this."),
    ("Worth updating", "A fix or a feature you will notice."),
    ("Minor", "A rare case or a small polish."),
    ("Internal", "Nothing changes for you: tests, builds, documents for developers."),
]
FOR_TASERS = re.compile(r"^\s*for tasers\s*:\s*(.*)$", re.IGNORECASE)
IMPACT = re.compile(r"^\s*impact\s*:\s*(.*)$", re.IGNORECASE)


def escape(text):
    """Text shown as written, with Chimera's issues linked"""
    text = text.replace("\\", "\\\\")
    for c in "*_`[]<>|":
        text = text.replace(c, "\\" + c)
    return ISSUE.sub(lambda m: f"[chimera#{m.group(1)}]({CHIMERA}{m.group(1)})", text)


def commit_link(repo, sha):
    return f"[`{sha[:7]}`](https://github.com/{repo}/commit/{sha})"


def line(repo, sha, subject):
    """One commit as a list item: its short hash linked, then its title"""
    return f"- {commit_link(repo, sha)} {escape(subject) or '(no title)'}"


def level_of(text):
    """The level an Impact line names, or None. Case is not minded, and
    anything after the name ("Update now: movies may desync") is allowed."""
    t = text.strip().lower()
    for name, _ in LEVELS:
        n = name.lower()
        if t == n or (t.startswith(n) and not t[len(n)].isalnum()):
            return name
    return None


def parse(message):
    """(title, sentence, level) of a commit message. sentence and level are
    None unless the body's first paragraph is a For TASers line (it may wrap)
    followed by an Impact line that names one of the four levels."""
    lines = [l.rstrip() for l in message.replace("\r\n", "\n").replace("\r", "\n").split("\n")]
    i = 0
    while i < len(lines) and not lines[i].strip():
        i += 1
    title = []
    while i < len(lines) and lines[i].strip():
        title.append(lines[i].strip())
        i += 1
    while i < len(lines) and not lines[i].strip():
        i += 1
    m = FOR_TASERS.match(lines[i]) if i < len(lines) else None
    if not m:
        return " ".join(title), None, None
    sentence = [m.group(1).strip()]
    i += 1
    level = None
    while i < len(lines) and lines[i].strip():
        im = IMPACT.match(lines[i])
        if im:
            level = level_of(im.group(1))
            break
        sentence.append(lines[i].strip())
        i += 1
    sentence = " ".join(s for s in sentence if s)
    if not sentence or level is None:
        return " ".join(title), None, None
    return " ".join(title), sentence, level


def section(repo, since, to, commits):
    """commits: (sha, message), newest first"""
    out = ["### What changed", ""]
    if since is None:
        out.append("This is the first nightly.")
        return "\n".join(out) + "\n"
    since_link = f"[{since}](https://github.com/{repo}/releases/tag/{since})"
    if not commits:
        out.append(f"Nothing since {since_link}: this is the same commit.")
        return "\n".join(out) + "\n"
    n = len(commits)
    out.append(f"{n} commit{'s' if n != 1 else ''} since {since_link}.")
    groups = {name: [] for name, _ in LEVELS}
    undescribed = []
    for sha, message in commits:
        title, sentence, level = parse(message)
        if level is None:
            undescribed.append((sha, title))
        else:
            groups[level].append((sha, title, sentence))
    top = next((name for name, _ in LEVELS if groups[name]), None)
    # said only of a change users will see: "rated Internal" tells nobody anything
    if top not in (None, "Internal"):
        out += ["", f"The most important change described below is rated **{top}**."]

    def more(count):
        return f"- and [{count} more](https://github.com/{repo}/compare/{since}...{to})"

    for name, meaning in LEVELS:
        entries = groups[name]
        if not entries:
            continue
        out += ["", f"#### {name}", "", meaning, ""]
        if name == "Internal":
            out += [line(repo, sha, title) for sha, title, _ in entries[:MOST]]
            if len(entries) > MOST:
                out.append(more(len(entries) - MOST))
            continue
        for sha, title, sentence in entries:
            out.append(f"- {escape(sentence)}")
            out.append(f"  {commit_link(repo, sha)} {escape(title) or '(no title)'}")
    if undescribed:
        out += ["", "#### Not described", "",
                "These commits do not say what they change for TASers (older commits, and some from contributors):", ""]
        out += [line(repo, sha, title) for sha, title in undescribed[:MOST]]
        if len(undescribed) > MOST:
            out.append(more(len(undescribed) - MOST))
    return "\n".join(out) + "\n"


def git(args, cwd=None):
    return subprocess.run(["git"] + args, cwd=cwd, capture_output=True, check=True,
                          text=True, encoding="utf-8", errors="replace").stdout


def commits_between(since, to, cwd=None):
    """(sha, message) of every commit after since up to to, merges left out,
    newest first. Raises when the history is shallow (the list would stop at
    the clone's edge and be wrong) or a name is not there."""
    if git(["rev-parse", "--is-shallow-repository"], cwd).strip() == "true":
        raise RuntimeError("the clone is shallow")
    log = git(["log", "-z", "--no-merges", "--format=%H%n%B", f"{since}..{to}", "--"], cwd)
    out = []
    for rec in log.split("\0"):
        rec = rec.lstrip("\n")
        if not rec:
            continue
        sha, _, message = rec.partition("\n")
        out.append((sha, message))
    return out


def self_test():
    failures = 0

    def check(what, got, want):
        nonlocal failures
        if got != want:
            failures += 1
            print(f"FAIL {what}:\n  got  {got!r}\n  want {want!r}")

    repo = "ToolAssisted-run/chimera-core-x68k"
    sha = "151d92ad0123456789abcdef0123456789abcdef"
    tag = "nightly-2026-10-21"
    check("a Chimera issue is linked to Chimera",
          line(repo, sha, "fix(x68k): more floppies (chimera#352, chimera #26)"),
          f"- [`151d92a`](https://github.com/{repo}/commit/{sha}) fix(x68k): more floppies "
          f"([chimera#352]({CHIMERA}352), [chimera#26]({CHIMERA}26))")
    check("a core's own issue is left for GitHub to link",
          line(repo, sha, "fix: the menu (#4)"),
          f"- [`151d92a`](https://github.com/{repo}/commit/{sha}) fix: the menu (#4)")
    check("markdown in a subject is shown as written",
          line(repo, sha, "feat: *bold* [x] <y> a|b `c`"),
          f"- [`151d92a`](https://github.com/{repo}/commit/{sha}) feat: \\*bold\\* \\[x\\] \\<y\\> a\\|b \\`c\\`")
    check("a word ending in chimera is not an issue",
          line(repo, sha, "notchimera#5"),
          f"- [`151d92a`](https://github.com/{repo}/commit/{sha}) notchimera#5")
    check("no earlier nightly", section(repo, None, sha, []), "### What changed\n\nThis is the first nightly.\n")
    check("the same commit", section(repo, tag, sha, []),
          f"### What changed\n\nNothing since [{tag}](https://github.com/{repo}/releases/tag/{tag}): this is the same commit.\n")
    many = section(repo, tag, sha, [(sha, f"c{i}") for i in range(MOST + 3)])
    check("a long list ends with a link to the rest", many.splitlines()[-1],
          f"- and [3 more](https://github.com/{repo}/compare/{tag}...{sha})")
    only_internal = section(repo, tag, sha, [(sha, "ci: a step renamed\n\nFor TASers: Nothing changes.\nImpact: Internal")])
    check("only Internal changes give no rating", "rated" in only_internal, False)
    check("one commit is a commit", section(repo, tag, sha, [(sha, "x")]).splitlines()[2],
          f"1 commit since [{tag}](https://github.com/{repo}/releases/tag/{tag}).")

    # what a message is read as
    check("described", parse("fix: a\n\nFor TASers: Movies replay.\nImpact: Update now\n\nMore."),
          ("fix: a", "Movies replay.", "Update now"))
    check("a sentence that wraps, any case, a reason after the level",
          parse("fix: a\n\nfor taSers:  One\ntwo.\nIMPACT: update now: movies may desync\n"),
          ("fix: a", "One two.", "Update now"))
    check("Windows line ends", parse("fix: a\r\n\r\nFor TASers: Yes.\r\nImpact: Minor\r\n"),
          ("fix: a", "Yes.", "Minor"))
    check("a level that is not one of the four", parse("fix: a\n\nFor TASers: Yes.\nImpact: Urgent\n"),
          ("fix: a", None, None))
    check("a level that only starts like one", parse("fix: a\n\nFor TASers: Yes.\nImpact: Minority\n"),
          ("fix: a", None, None))
    check("no Impact line", parse("fix: a\n\nFor TASers: Yes.\n"), ("fix: a", None, None))
    check("an empty sentence", parse("fix: a\n\nFor TASers:\nImpact: Minor\n"), ("fix: a", None, None))
    check("For TASers not first in the body",
          parse("fix: a\n\nSomething.\n\nFor TASers: Yes.\nImpact: Minor\n"), ("fix: a", None, None))
    check("no body", parse("fix: a\n"), ("fix: a", None, None))
    check("an empty message", parse(""), ("", None, None))

    # the script on a repository made for it: every level, a merge, odd text
    with tempfile.TemporaryDirectory() as d:
        env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull,
                   GIT_AUTHOR_NAME="t", GIT_AUTHOR_EMAIL="t@example.com",
                   GIT_COMMITTER_NAME="t", GIT_COMMITTER_EMAIL="t@example.com")

        def run(*args):
            return subprocess.run(["git", "-c", "commit.gpgsign=false", "-c", "init.defaultBranch=main"] + list(args),
                                  cwd=d, env=env, capture_output=True, check=True,
                                  text=True, encoding="utf-8", errors="replace").stdout

        def commit(message):
            run("commit", "-q", "--allow-empty", "--allow-empty-message", "-m", message)
            return run("rev-parse", "HEAD").strip()

        run("init", "-q")
        commit("chore: the start")
        run("tag", "nightly-2026-12-12")
        old = commit("fix: an old commit, written before issue 822")
        minor = commit("fix(ui): the box is wider\n\nFor TASers: Long names fit.\nImpact: Minor\n\nDetail.")
        run("checkout", "-q", "-b", "side")
        now = commit("fix(engine): states load right\n\nFor TASers: A movie that\n"
                     "loads a state no longer desyncs (chimera#5).\nImpact: Update now\n")
        run("checkout", "-q", "main")
        internal = commit("test: a new test\n\nFor TASers: Nothing changes.\nImpact: Internal")
        run("merge", "-q", "--no-ff", "-m", "Merge branch 'side'\n\nFor TASers: Merged.\nImpact: Minor", "side")
        odd = commit("feat: *odd* é \t tab\n\nFor TASers: Uses <b>|x|</b> and `y`—z.\nImpact: Worth updating")
        empty = commit("")
        head = run("rev-parse", "HEAD").strip()
        r = f"https://github.com/{repo}"
        got = section(repo, "nightly-2026-12-12", head, commits_between("nightly-2026-12-12", head, d))
        want = "\n".join([
            "### What changed",
            "",
            f"6 commits since [nightly-2026-12-12]({r}/releases/tag/nightly-2026-12-12).",
            "",
            "The most important change described below is rated **Update now**.",
            "",
            "#### Update now",
            "",
            LEVELS[0][1],
            "",
            f"- A movie that loads a state no longer desyncs ([chimera#5]({CHIMERA}5)).",
            f"  [`{now[:7]}`]({r}/commit/{now}) fix(engine): states load right",
            "",
            "#### Worth updating",
            "",
            LEVELS[1][1],
            "",
            "- Uses \\<b\\>\\|x\\|\\</b\\> and \\`y\\`—z.",
            f"  [`{odd[:7]}`]({r}/commit/{odd}) feat: \\*odd\\* é \t tab",
            "",
            "#### Minor",
            "",
            LEVELS[2][1],
            "",
            "- Long names fit.",
            f"  [`{minor[:7]}`]({r}/commit/{minor}) fix(ui): the box is wider",
            "",
            "#### Internal",
            "",
            LEVELS[3][1],
            "",
            f"- [`{internal[:7]}`]({r}/commit/{internal}) test: a new test",
            "",
            "#### Not described",
            "",
            "These commits do not say what they change for TASers (older commits, and some from contributors):",
            "",
            f"- [`{empty[:7]}`]({r}/commit/{empty}) (no title)",
            f"- [`{old[:7]}`]({r}/commit/{old}) fix: an old commit, written before issue 822",
        ]) + "\n"
        check("a made-up repository's notes", got, want)
        if got != want:
            print(got)
        check("a range with no commits",
              section(repo, "nightly-2026-12-12", head, commits_between(head, head, d)),
              f"### What changed\n\nNothing since [nightly-2026-12-12]({r}/releases/tag/nightly-2026-12-12): "
              "this is the same commit.\n")
        missing = False
        try:
            commits_between("nightly-1999-01-01", head, d)
        except subprocess.CalledProcessError:
            missing = True
        check("a tag that is not there is an error", missing, True)
        clone = os.path.join(d, "shallow")
        subprocess.run(["git", "clone", "-q", "--depth", "3", "file://" + d, clone],
                       env=env, capture_output=True, check=True)
        shallow = False
        try:
            commits_between("HEAD~1", "HEAD", clone)
        except RuntimeError:
            shallow = True
        check("a shallow clone is an error", shallow, True)

    print(f"release-changes self-test: {'all passed' if failures == 0 else f'{failures} failed'}")
    return 1 if failures else 0


def main(argv):
    if argv[1:] == ["--self-test"]:
        return self_test()
    args = dict(zip(argv[1::2], argv[2::2]))
    if "--repo" not in args or "--to" not in args:
        print(__doc__, file=sys.stderr)
        return 2
    since = args.get("--since") or None
    try:
        commits = commits_between(since, args["--to"]) if since else []
    except (subprocess.CalledProcessError, RuntimeError, OSError) as e:
        print(f"release-changes: the history cannot be read: {getattr(e, 'stderr', '') or e}", file=sys.stderr)
        return 1
    sys.stdout.write(section(args["--repo"], since, args["--to"], commits))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
