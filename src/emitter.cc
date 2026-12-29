#include "emitter.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stack>
#include <vector>

#include "meta/template.h"
#include "sydney.h"
#include "util.h"

namespace syd_emitter {
std::string resolve_href(const std::string &href) {
  if (href.empty() || href.starts_with("#") || href.starts_with("//") ||
      href.starts_with("mailto:") || href.find("://") != std::string::npos) {
    return href;
  }

  std::string path = href;
  std::string fragment;

  if (size_t hash = path.find('#'); hash != std::string::npos) {
    fragment = path.substr(hash);
    path.resize(hash);
  }

  if (path.ends_with(".md")) {
    path.resize(path.size() - 3);
    path += ".html";
  } else if (!std::filesystem::path(path).has_extension()) {
    path += ".html";
  }

  return path + fragment;
}

std::string html_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size());

  for (char c : s) {
    switch (c) {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      default:
        out += c;
    }
  }

  return out;
}

std::string json_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size());

  for (char c : s) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          out += std::format("\\u{:04x}", static_cast<unsigned>(c));
        } else {
          out += c;
        }
    }
  }

  return out;
}

void put_kgraph(const Universe &uv, const Args &sa) {
  std::vector<std::filesystem::path> by_id(uv.notes.size());
  for (const auto &[p, idx] : uv.path_mapping) by_id[idx] = p;

  std::filesystem::path out = sa.out_dir / "kgraph.json";
  std::cout << "INFO: putting knowledge graph " << std::string(out) << "\n";

  std::ofstream file(out);

  file << "{\n  \"nodes\": [\n";

  for (uint32_t i = 0; i < by_id.size(); ++i) {
    auto rel = std::filesystem::relative(by_id[i], sa.root_dir);
    auto url = std::filesystem::path(rel).replace_extension(".html");

    file << "    {\"id\": " << i << ", \"path\": \""
         << json_escape(rel.generic_string()) << "\", \"url\": \""
         << json_escape(url.generic_string()) << "\"}"
         << (i + 1 < by_id.size() ? "," : "") << "\n";
  }

  file << "  ],\n  \"links\": [\n";

  const auto &offsets = uv.kgraph.out_offsets;
  const auto &adjacency = uv.kgraph.out_adjacency;

  bool first = true;
  for (uint32_t u = 0; u + 1 < offsets.size(); ++u) {
    for (uint32_t k = offsets[u]; k < offsets[u + 1]; ++k) {
      if (!first) file << ",\n";

      file << "    [" << u << ", " << adjacency[k] << "]";
      first = false;
    }
  }

  file << (first ? "" : "\n") << "  ]\n}\n";
}

struct Excerpt {
  std::filesystem::path path;
  std::string tag;
};

Excerpt parse_excerpt(const std::string &body) {
  Excerpt ex;

  ex.path = md::excerpt_path(body);

  size_t at = body.find('@');

  if (at != std::string::npos) {
    size_t open = body.find('"', at);
    size_t close = open == std::string::npos
                       ? std::string::npos
                       : body.find('"', open + 1);

    if (close != std::string::npos) {
      ex.tag = body.substr(open + 1, close - open - 1);
    }
  }

  return ex;
}

// {{github.com/owner/repo/path/to/file @ "ref:first-last"}} embeds lines
// first..last of a file as it was at a git ref. Lines are 1-based and
// inclusive; "ref:n" is a single line and "ref" alone is the whole file.
struct Snippet {
  std::string owner, repo, path, ref;
  uint32_t first = 0, last = 0;
};

// Everything in a snippet ends up in a URL handed to the shell, so only
// characters that are inert there are accepted.
bool is_snippet_word(const std::string &s) {
  if (s.empty() || s.starts_with("-") || s.find("..") != std::string::npos) {
    return false;
  }

  for (char c : s) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' &&
        c != '-' && c != '/') {
      return false;
    }
  }

  return true;
}

std::optional<Snippet> parse_snippet(const std::string &body) {
  const Excerpt ex = parse_excerpt(body);

  std::string path = ex.path.generic_string();

  if (path.starts_with("https://")) {
    path = path.substr(8);
  }

  // github.com / owner / repo / path
  const size_t owner = path.find('/');
  const size_t repo =
      owner == std::string::npos ? owner : path.find('/', owner + 1);
  const size_t file =
      repo == std::string::npos ? repo : path.find('/', repo + 1);

  if (file == std::string::npos) {
    return std::nullopt;
  }

  Snippet sn;
  sn.owner = path.substr(owner + 1, repo - owner - 1);
  sn.repo = path.substr(repo + 1, file - repo - 1);
  sn.path = path.substr(file + 1);

  const size_t colon = ex.tag.find(':');
  sn.ref = ex.tag.substr(0, colon);

  if (colon != std::string::npos) {
    const std::string lines = ex.tag.substr(colon + 1);
    const size_t dash = lines.find('-');

    const std::string first = lines.substr(0, dash);
    const std::string last =
        dash == std::string::npos ? first : lines.substr(dash + 1);

    const auto is_number = [](const std::string &s) {
      return !s.empty() && s.size() < 8 &&
             std::all_of(s.begin(), s.end(),
                         [](unsigned char c) { return std::isdigit(c); });
    };

    if (!is_number(first) || !is_number(last)) {
      return std::nullopt;
    }

    sn.first = std::stoul(first);
    sn.last = std::stoul(last);

    if (sn.first == 0 || sn.last < sn.first) {
      return std::nullopt;
    }
  }

  if (!is_snippet_word(sn.owner) || !is_snippet_word(sn.repo) ||
      !is_snippet_word(sn.path) || !is_snippet_word(sn.ref) ||
      sn.owner.find('/') != std::string::npos ||
      sn.ref.find('/') != std::string::npos) {
    return std::nullopt;
  }

  return sn;
}

std::string snippet_href(const Snippet &sn) {
  std::string href = std::format("https://github.com/{}/{}/blob/{}/{}",
                                 sn.owner, sn.repo, sn.ref, sn.path);

  if (sn.first != 0) {
    href += std::format("#L{}", sn.first);

    if (sn.last != sn.first) {
      href += std::format("-L{}", sn.last);
    }
  }

  return href;
}

std::string snippet_label(const Snippet &sn) {
  std::string label = sn.repo + "/" + sn.path;

  if (sn.first != 0) {
    label += std::format(":{}", sn.first);

    if (sn.last != sn.first) {
      label += std::format("-{}", sn.last);
    }
  }

  return label + " @ " + sn.ref;
}

std::string snippet_lang(const Snippet &sn) {
  std::string ext = std::filesystem::path(sn.path).extension().string();

  if (ext == ".h" || ext == ".hpp" || ext == ".cc" || ext == ".cpp") {
    return "cpp";
  }

  return ext.empty() ? "plaintext" : ext.substr(1);
}

// A commit never changes, so a file fetched at a commit hash is kept and
// reused. A branch or tag can move, so those are fetched every time.
std::optional<std::filesystem::path> snippet_cache(const Snippet &sn) {
  const bool is_hash =
      sn.ref.size() >= 7 &&
      std::all_of(sn.ref.begin(), sn.ref.end(),
                  [](unsigned char c) { return std::isxdigit(c); });

  const char *xdg = std::getenv("XDG_CACHE_HOME");
  const char *home = std::getenv("HOME");

  if (!is_hash || (!xdg && !home)) {
    return std::nullopt;
  }

  const std::filesystem::path root =
      xdg ? std::filesystem::path(xdg) : std::filesystem::path(home) / ".cache";

  return root / "sny" / sn.owner / sn.repo / sn.ref / sn.path;
}

std::optional<std::string> fetch_snippet(const Snippet &sn) {
  const auto cache = snippet_cache(sn);

  if (cache && std::filesystem::exists(*cache)) {
    std::ifstream file(*cache);
    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
  }

  const std::string url =
      std::format("https://raw.githubusercontent.com/{}/{}/{}/{}", sn.owner,
                  sn.repo, sn.ref, sn.path);

  std::cout << "INFO: fetching snippet " << url << "\n";

  const std::string cmd = "curl -fsSL --max-time 30 '" + url + "'";
  FILE *pipe = popen(cmd.c_str(), "r");

  if (!pipe) {
    return std::nullopt;
  }

  std::string out;
  char chunk[4096];

  for (size_t n; (n = fread(chunk, 1, sizeof(chunk), pipe)) > 0;) {
    out.append(chunk, n);
  }

  if (pclose(pipe) != 0) {
    return std::nullopt;
  }

  if (cache) {
    std::filesystem::create_directories(cache->parent_path());
    std::ofstream(*cache) << out;
  }

  return out;
}

// Lines first..last of a file, without the final newline.
std::optional<std::string> snippet_lines(const std::string &file,
                                         const Snippet &sn) {
  if (sn.first == 0) {
    return file.ends_with("\n") ? file.substr(0, file.size() - 1) : file;
  }

  size_t beg = 0;

  for (uint32_t line = 1; line < sn.first; ++line) {
    beg = file.find('\n', beg);

    if (beg == std::string::npos) {
      return std::nullopt;
    }

    ++beg;
  }

  size_t end = beg;

  for (uint32_t line = sn.first; line <= sn.last; ++line) {
    if (end >= file.size()) {
      return std::nullopt;
    }

    end = file.find('\n', end);
    end = end == std::string::npos ? file.size() : end + 1;
  }

  if (end > beg && file[end - 1] == '\n') {
    --end;
  }

  return file.substr(beg, end - beg);
}

// Lines cut from inside a function or a list keep its indentation, so the
// indent every non-blank line shares is removed.
std::string dedent(const std::string &code) {
  size_t shared = std::string::npos;

  for (size_t beg = 0; beg < code.size();) {
    size_t end = code.find('\n', beg);
    end = end == std::string::npos ? code.size() : end;

    const size_t text = code.find_first_not_of(" \t", beg);

    if (text < end) {
      shared = std::min(shared, text - beg);
    }

    beg = end + 1;
  }

  if (shared == std::string::npos || shared == 0) {
    return code;
  }

  std::string out;
  out.reserve(code.size());

  for (size_t beg = 0; beg < code.size();) {
    size_t end = code.find('\n', beg);
    end = end == std::string::npos ? code.size() : end;

    if (end - beg > shared) {
      out.append(code, beg + shared, end - beg - shared);
    }

    if (end < code.size()) {
      out += '\n';
    }

    beg = end + 1;
  }

  return out;
}

void put_note(const std::filesystem::path &p, const Universe &uv,
              const md::Note &note, const Args &sa) {
  auto rel = std::filesystem::relative(p, sa.root_dir);
  std::cout << "INFO: putting note " << std::string(rel) << "\n";

  auto base = (sa.out_dir / rel).replace_extension(".html");
  auto parent = base.parent_path();

  if (!std::filesystem::exists(parent)) {
    std::filesystem::create_directories(parent);
  }

  std::ofstream file = std::ofstream(base);
  std::string buf;
  buf.reserve(64 * 1024);

  uint32_t depth = 0;

  const auto node_text = [&](const md::Note &n, const md::Node &node) {
    if (node.kind == md::NodeKind::Doc) {
      return rel.string();
    }

    if (node.kind == md::NodeKind::IntLink ||
        node.kind == md::NodeKind::ExtLink ||
        node.kind == md::NodeKind::Image ||
        node.kind == md::NodeKind::Video) {
      return resolve_href(node.text.to_str(n.source));
    }

    if (node.kind == md::NodeKind::Excerpt) {
      return resolve_href(parse_excerpt(node.text.to_str(n.source)).path.string());
    }

    if (node.kind == md::NodeKind::CodeBlock) {
      const std::string lang = node.text.to_str(n.source);
      return html_escape(lang.empty() ? "plaintext" : lang);
    }

    return html_escape(node.text.to_str(n.source));
  };

  std::stack<uint32_t> closes{};

  const auto drain = [&](const md::Note &n, uint32_t i) {
    while (!closes.empty() && !n.g.is_child(i + 1, closes.top())) {
      const md::Node &close = n.g.nodes[closes.top()];

      depth -= meta::tmpl_indent_step(close.kind);
      meta::tmpl_put_footer(close.kind, node_text(n, close), close.aux, depth,
                            buf);

      closes.pop();
    }
  };

  const auto emit = [&](const md::Note &n, uint32_t i) {
    const md::Node &curr = n.g.nodes[i];

    meta::tmpl_put_header(curr.kind, node_text(n, curr), curr.aux, depth, buf);
    depth += meta::tmpl_indent_step(curr.kind);

    closes.push(i);
    drain(n, i);
  };

  // A snippet has no children in the note: its link and code are fetched and
  // written here, between its own header and footer.
  const auto snippet = [&](const md::Note &n, uint32_t i) {
    const md::Node &curr = n.g.nodes[i];
    const std::string body = curr.text.to_str(n.source);

    meta::tmpl_put_header(curr.kind, "", curr.aux, depth, buf);
    depth += meta::tmpl_indent_step(curr.kind);

    const std::optional<Snippet> sn = parse_snippet(body);
    const std::optional<std::string> file =
        sn ? fetch_snippet(*sn) : std::nullopt;
    const std::optional<std::string> code =
        file ? snippet_lines(*file, *sn) : std::nullopt;

    if (!sn) {
      std::cout << "ERROR: snippet could not parse " << body << "\n";
    } else if (!file) {
      std::cout << "ERROR: snippet could not fetch " << snippet_href(*sn)
                << "\n";
    } else if (!code) {
      std::cout << "ERROR: snippet lines are out of range in "
                << snippet_href(*sn) << "\n";
    } else {
      const md::NodeKind src = md::NodeKind::SnippetSrc;
      const md::NodeKind text = md::NodeKind::Text;
      const md::NodeKind block = md::NodeKind::CodeBlock;

      meta::tmpl_indent(depth, buf);
      meta::tmpl_put_header(src, snippet_href(*sn), 0, depth, buf);
      meta::tmpl_put_header(text, html_escape(snippet_label(*sn)), 0, depth,
                            buf);
      meta::tmpl_put_footer(src, snippet_href(*sn), 0, depth, buf);
      buf += "\n";

      meta::tmpl_put_header(block, snippet_lang(*sn), 0, depth, buf);
      meta::tmpl_put_header(text, html_escape(dedent(*code)), 0, depth, buf);
      meta::tmpl_put_footer(block, snippet_lang(*sn), 0, depth, buf);
    }

    depth -= meta::tmpl_indent_step(curr.kind);
    meta::tmpl_put_footer(curr.kind, "", curr.aux, depth, buf);

    drain(n, i);
  };

  // Embedding is capped at depth 1, so the target range is walked by a plain
  // inner loop that skips any excerpts it finds rather than recursing.
  const auto embed = [&](const md::Note &n, uint32_t begin, uint32_t end) {
    std::stack<uint32_t> outer;
    closes.swap(outer);

    for (uint32_t i = begin; i < end; ++i) {
      const md::Node &curr = n.g.nodes[i];

      if (curr.kind == md::NodeKind::Snippet) {
        snippet(n, i);
        continue;
      }

      if (curr.kind == md::NodeKind::Excerpt) {
        const std::string body = curr.text.to_str(n.source);
        const md::NodeKind kind = md::NodeKind::ExcerptNested;

        meta::tmpl_put_header(kind, body, curr.aux, depth, buf);
        meta::tmpl_put_footer(kind, body, curr.aux, depth, buf);

        drain(n, i);
        continue;
      }

      emit(n, i);
    }

    closes.swap(outer);
  };

  for (uint32_t i = 1; i < note.g.nodes.size(); ++i) {
    const md::Node &curr = note.g.nodes[i];

    if (curr.kind == md::NodeKind::Snippet) {
      snippet(note, i);
      continue;
    }

    if (curr.kind != md::NodeKind::Excerpt) {
      emit(note, i);
      continue;
    }

    const Excerpt ex = parse_excerpt(curr.text.to_str(note.source));
    const auto target = uv.path_mapping.find(
        (sa.root_dir / rel.parent_path() / ex.path).lexically_normal());

    meta::tmpl_put_header(curr.kind, node_text(note, curr), curr.aux, depth,
                          buf);
    depth += meta::tmpl_indent_step(curr.kind);

    if (target == uv.path_mapping.end()) {
      std::cout << "ERROR: excerpt could not resolve " << std::string(ex.path)
                << "\n";
    } else {
      const md::Note &from = uv.notes[target->second];

      if (ex.tag.empty()) {
        embed(from, 2, from.g.end_idx[1]);
      } else if (const auto at = from.tags.find(ex.tag); at == from.tags.end()) {
        std::cout << "ERROR: excerpt could not resolve tag " << ex.tag << " in "
                  << std::string(ex.path) << "\n";
      } else {
        embed(from, at->second, from.g.end_idx[at->second]);
      }
    }

    depth -= meta::tmpl_indent_step(curr.kind);
    meta::tmpl_put_footer(curr.kind, node_text(note, curr), curr.aux, depth,
                          buf);

    drain(note, i);
  }


  file << buf;
}

void put_assets(const Args &sa) {
  for (const auto &entry :
       std::filesystem::recursive_directory_iterator(sa.root_dir)) {
    if (!entry.is_regular_file()) {
      continue;
    }

    const std::filesystem::path &p = entry.path();

    if (p.extension() == ".md") {
      continue;
    }

    auto rel = std::filesystem::relative(p, sa.root_dir);
    auto out = sa.out_dir / rel;

    std::cout << "INFO: copying asset " << std::string(rel) << "\n";

    std::filesystem::create_directories(out.parent_path());
    std::filesystem::copy_file(p, out,
                               std::filesystem::copy_options::update_existing);
  }
}

void put(const Universe &uv, const Args &sa) {
  for (const auto &[p, note_idx] : uv.path_mapping) {
    put_note(p, uv, uv.notes[note_idx], sa);
  }

  put_assets(sa);
  put_kgraph(uv, sa);
}
}  // namespace syd_emitter
