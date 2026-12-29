#include "Agents.h"
#include "Door.h"
#include "Files.h"
#include <wincrypt.h>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <thread>

using nlohmann::json;
using chubby::LocalPipe;

namespace agents {
    namespace {
        std::wstring service;
        bool installed;
        std::mutex output, naming;

        std::unique_ptr<LocalPipe> connect() { return knock(service, installed); }
        std::string agent = "An agent";

        // Give MCP clients the very same duck Explorer shows, even offline.
        json serverInfo() {
            json server = {{"name","chubbylight"},{"title","ChubbyLight"},{"version","1"}};
            const auto resource = [](LPCWSTR type, int id) {
                return FindResourceW(nullptr, MAKEINTRESOURCEW(id), type);
            };
            const auto group = resource(RT_GROUP_ICON, 1);
            const auto icons = static_cast<PBYTE>(LockResource(LoadResource(nullptr, group)));
            if (!icons) return server;
            const auto icon = resource(RT_ICON, LookupIconIdFromDirectoryEx(icons, TRUE, 32, 32, LR_DEFAULTCOLOR));
            const auto png = static_cast<PBYTE>(LockResource(LoadResource(nullptr, icon)));
            const auto size = SizeofResource(nullptr, icon);
            if (!png || size < 8 || memcmp(png, "\x89PNG\r\n\x1a\n", 8)) return server;
            constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
            DWORD length = 0;
            if (!CryptBinaryToStringA(png, size, flags, nullptr, &length)) return server;
            std::string image(length, '\0');
            if (!CryptBinaryToStringA(png, size, flags, image.data(), &length)) return server;
            image.resize(length);
            server["icons"] = json::array({{{"src","data:image/png;base64," + image},{"mimeType","image/png"},{"sizes",{"32x32"}}}});
            return server;
        }

        json computers() {
            Talk talk(connect());
            talk.say({{"computers",true}});
            return talk.hear().at("computers");
        }

        // A conversation with the other PC that has said yes to it.
        Talk reach(const std::string &id, const std::string &name) {
            Talk talk(connect());
            talk.say({{"to",id},{"feature",feature}});
            const auto answer = talk.hear();
            if (answer.at("ok") == true) return talk;
            const auto reason = answer.value("reason", std::string{});
            throw std::runtime_error(
                reason == "permission" ? name + " doesn't let AI agents on this PC work there. A person can allow it on " + name + " in ChubbyLight, under Settings, Host, AI agents" :
                reason == "stopped" ? "A person stopped AI agents on " + name + ". Only they can allow it again, on " + name + " in ChubbyLight. Ask them, and don't look for another way in" :
                reason == "missing" ? "AI agents isn't part of ChubbyLight on " + name :
                reason == "nobody" ? "Nobody is signed in to Windows on " + name + ". Agents work with the rights of the signed-in user" :
                name + " can't be reached. It may be off, asleep or not in this network");
        }

        Talk reach(const std::string &pc) {
            std::string names;
            for (const auto &computer : computers()) {
                const auto name = computer.at("name").get<std::string>();
                if (!_stricmp(name.c_str(), pc.c_str())) return reach(computer.at("id"), name);
                names += (names.empty() ? "" : ", ") + name;
            }
            throw std::runtime_error("There is no PC \"" + pc + "\" in this Hive. " + (names.empty() ? "It has no other PCs" : "There is " + names));
        }

        json asked(json request) {
            std::lock_guard lock(naming);
            request["agent"] = agent;
            return request;
        }

        json good(json answer) {
            if (answer.at("ok") != true) throw std::runtime_error(answer.value("error", std::string{"The other PC couldn't do this"}));
            return answer;
        }

        json text(const std::string &words) { return {{"type","text"},{"text",words}}; }

        std::string summary(const json &sum, const std::string &where) {
            auto words = "Copied " + sum.at("files").dump() + " files to " + where + ".";
            for (const auto &left : sum.at("skipped")) words += "\nLeft out " + left.at("path").get<std::string>() + ": " + left.at("reason").get<std::string>();
            return words;
        }

        json taskText(const json &task) {
            auto words = task.at("output").get<std::string>();
            if (task.at("missed") != 0) words = "[" + task.at("missed").dump() + " older characters were dropped]\n" + words;
            if (!words.empty() && words.back() != '\n') words += '\n';
            if (task.at("more") != 0) words += "[" + task.at("more").dump() + " more characters. Call task with id " + task.at("id").dump() + " to read on]\n";
            words += task.at("running") == true ? "[Task " + task.at("id").dump() + " is still running]" : "[Ended with code " + task.at("code").dump() + "]";
            return json::array({text(words)});
        }

        json sight(const json &view) {
            const auto whole = view.at("whole");
            const bool part = whole != json{view.at("width"), view.at("height")};
            auto words = "The picture is " + view.at("width").dump() + " x " + view.at("height").dump() + "." +
                         (part ? " It shows a part. Positions for control still count in the whole screen, which is " + whole[0].dump() + " x " + whole[1].dump() + "." : "") + " This PC has " + view.at("screens").dump() + " screens. Windows, front to back:";
            for (const auto &window : view.at("windows")) words += "\n" + window.at("area").dump() + " " + window.at("title").get<std::string>() + (window.at("front") == true ? " (active)" : "");
            return json::array({{{"type","image"},{"data",view.at("picture")},{"mimeType","image/jpeg"}}, text(words)});
        }

        json call(const std::string &name, const json &given) {
            if (name == "computers") {
                std::string words;
                for (const auto &computer : computers()) {
                    const auto title = computer.at("name").get<std::string>();
                    words += (words.empty() ? "" : "\n") + title + ": ";
                    if (computer.at("online") != true) {
                        words += "offline";
                        continue;
                    }
                    try {
                        auto talk = reach(computer.at("id"), title);
                        talk.say(asked({{"do","hello"}}));
                        const auto answer = good(talk.hear());
                        words += "ready. " + answer.at("user").get<std::string>() + " is signed in, home folder " + answer.at("folder").get<std::string>() +
                                 ", " + answer.at("screens").dump() + " screens";
                    } catch (const std::exception &error) { words += error.what(); }
                }
                return json::array({text(words.empty() ? "This Hive has no other PCs" : words)});
            }
            auto talk = reach(given.at("pc").get<std::string>());
            auto request = asked(given);
            request.erase("pc");
            if (name == "send_files") {
                const std::filesystem::path source = wide(given.at("from"));
                if (!std::filesystem::exists(source)) throw std::runtime_error("There is no " + given.at("from").get<std::string>() + " on this PC");
                const auto folder = given.at("to_folder").get<std::string>();
                talk.say(asked({{"do","receive"},{"path",folder},{"name",files::name(source)},{"summary",given.value("summary", "")}}));
                good(talk.hear());
                return json::array({text(summary(files::send(talk, source), folder + " on " + given.at("pc").get<std::string>()))});
            }
            if (name == "fetch_files") {
                talk.say(asked({{"do","send"},{"path",given.at("from")},{"summary",given.value("summary", "")}}));
                good(talk.hear());
                const auto folder = given.at("to_folder").get<std::string>();
                return json::array({text(summary(files::receive(talk, wide(folder), files::name(wide(given.at("from")))), folder + " on this PC"))});
            }
            request["do"] = name == "read_file" ? "read" : name == "write_file" ? "write" : name == "edit_file" ? "edit" : name;
            talk.say(request);
            const auto answer = good(talk.hear());
            if (name == "run" || (name == "task" && answer.contains("output"))) return taskText(answer);
            if (name == "task") {
                std::string words;
                for (const auto &task : answer.at("tasks")) words += "Task " + task.at("id").dump() + (task.at("running") == true ? ", running: " : ", ended: ") + task.at("title").get<std::string>() + "\n";
                return json::array({text(words.empty() ? "No tasks" : words)});
            }
            if (name == "look" || name == "control") return sight(answer);
            if (name == "read_file") return json::array({text(answer.at("text")), text("[Lines " + answer.at("first").dump() + " to " + answer.at("last").dump() + " of " + answer.at("total").dump() + "]")});
            return json::array({text("Done")});
        }

        // Model Context Protocol, one line of JSON-RPC per message.
        json catalog() {
            const auto tool = [](const char *name, const char *text, json fields, std::vector<std::string> needed, bool reads = false) -> json {
                if (fields.contains("pc"))
                    fields["summary"] = {{"type","string"},{"maxLength",72},{"description",
                        "Short task shown on the other PC, e.g. Testing Doorlight or Installing ChubbyLight. "
                        "Reuse it across steps. No commands, paths, private data or secrets."}};
                return {{"name",name},{"description",text},{"annotations",{{"readOnlyHint",reads}}},
                        {"inputSchema",{{"type","object"},{"properties",std::move(fields)},{"required",needed}}}};
            };
            const auto field = [](const char *type, const char *text) -> json { return {{"type",type},{"description",text}}; };
            const auto pc = field("string", "Name of the PC");
            const auto wait = field("integer", "Seconds to wait for the end, 20 if left out, at most 600. Some programs give up on a tool after 60 seconds");
            const auto screen = field("integer", "1 is the main screen");
            const auto point = json{{"type","array"},{"items",{{"type","number"}}}};
            const auto path = field("string", "Full path on that PC");
            return json::array({
                tool("computers", "The other PCs of this home, and whether an agent on this PC may work on them now.", json::object(), {}, true),
                tool("run", "Runs a command on another PC as its signed-in user, without a window. If it takes longer than you wait, it keeps running as a task, and you follow it with task. "
                     "Everything it starts ends when a person stops agents there. Use open for programs that should stay.",
                     {{"pc",pc},{"command",field("string", "The command. PowerShell takes any number of lines, cmd only one")},
                      {"shell",{{"type","string"},{"enum",{"powershell","cmd"}},{"description","Windows PowerShell 5.1 if left out"}}},
                      {"folder",field("string", "Folder to run it in, the user's home folder if left out")},{"wait",wait}}, {"pc","command"}),
                tool("task", "Follows a command that is still running: waits for its end and gives the output you haven't read. It can also send input or stop it with everything it started. "
                     "Without an id it lists the tasks there.",
                     {{"pc",pc},{"id",field("integer", "Number of the task")},{"input",field("string", "Text for its standard input. End a line with \\n")},{"end_input",field("boolean", "End its standard input, after this text")},
                      {"stop",field("boolean", "Stop it")},{"wait",wait}}, {"pc"}),
                tool("open", "Opens a program, shortcut, file, folder or web address on another PC as if its user had double-clicked it. It stays open when you are done.",
                     {{"pc",pc},{"path",field("string", "Full path, name of a program or web address")},{"arguments",field("string", "Arguments for a program")}}, {"pc","path"}),
                tool("look", "A picture of a screen of another PC, with the titles and places of its windows.",
                     {{"pc",pc},{"screen",screen},{"area",{{"type","array"},{"items",{{"type","number"}}},{"description","Only this part, larger: left, top, width, height in the picture of the whole screen"}}}}, {"pc"}, true),
                tool("control", "Uses the mouse and keyboard of another PC and then gives a new picture. A person may be using this PC at the same time, so prefer run, open and files where they do the job. "
                     "Positions are pixels in the picture of the whole screen that look gives.",
                     {{"pc",pc},{"screen",screen},{"actions",{{"type","array"},{"description","One after another"},{"items",{{"type","object"},{"description","Exactly one of these, with its extras"},{"properties",{
                         {"window",field("string", "Bring the window with this in its title to the front")},
                         {"click",point},{"button",{{"type","string"},{"enum",{"left","right","middle"}}}},{"count",field("integer", "2 for a double-click")},
                         {"move",point},{"drag",{{"type","array"},{"items",{{"type","number"}}},{"description","x, y, and the x and y where it ends"}}},
                         {"scroll",field("integer", "Notches, positive is up")},{"at",point},
                         {"type",field("string", "Text to type")},{"keys",field("string", "Keys pressed together, such as ctrl+s or enter")},
                         {"wait",field("integer", "Milliseconds")}}}}}}}}, {"pc","actions"}),
                tool("read_file", "Reads lines of a text file on another PC.",
                     {{"pc",pc},{"path",path},{"line",field("integer", "First line, 1 if left out")},{"lines",field("integer", "How many, 1000 if left out")}}, {"pc","path"}, true),
                tool("write_file", "Writes a text file on another PC. It replaces what is there unless you append. Missing folders are created.",
                     {{"pc",pc},{"path",path},{"text",field("string", "The text")},{"append",field("boolean", "Add it to the end")}}, {"pc","path","text"}),
                tool("edit_file", "Replaces a piece of a text file on another PC. The old text must be in there exactly once, unless you replace all.",
                     {{"pc",pc},{"path",path},{"old",field("string", "The old text")},{"new",field("string", "The new text")},{"all",field("boolean", "Replace every occurrence")}}, {"pc","path","old","new"}),
                tool("send_files", "Copies a file or a whole folder of any size from this PC to another one. It keeps its name and replaces what has the same name there. If it breaks off, call it again and it continues.",
                     {{"pc",pc},{"from",field("string", "Full path on this PC")},{"to_folder",field("string", "Full path of the folder on that PC it goes into")}}, {"pc","from","to_folder"}),
                tool("fetch_files", "Copies a file or a whole folder of any size from another PC to this one. It keeps its name and replaces what has the same name here. If it breaks off, call it again and it continues.",
                     {{"pc",pc},{"from",path},{"to_folder",field("string", "Full path of the folder on this PC it goes into")}}, {"pc","from","to_folder"})});
        }

        void answer(const json &message) {
            std::lock_guard lock(output);
            std::cout << message.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
        }

        void handle(const json &message) {
            const auto id = message.at("id");
            const auto method = message.at("method").get<std::string>();
            const auto given = message.value("params", json::object());
            const auto result = [&](json value) { answer({{"jsonrpc","2.0"},{"id",id},{"result",std::move(value)}}); };
            if (method == "initialize") {
                const auto client = given.value("clientInfo", json::object());
                {
                    std::lock_guard lock(naming);
                    agent = client.value("title", client.value("name", agent));
                }
                result({{"protocolVersion",given.value("protocolVersion", std::string{"2025-06-18"})},{"capabilities",{{"tools",json::object()}}},
                        {"serverInfo",serverInfo()},
                        {"instructions","Work on the other PCs of this home through ChubbyLight: run commands, copy files, look at the screen and control programs. "
                                        "Include a brief summary of the task for the notification on the other PC. "
                                        "The people there see what you do and can stop you. If they do, stop and ask."}});
            } else if (method == "ping") result(json::object());
            else if (method == "tools/list") result({{"tools",catalog()}});
            else if (method == "tools/call") {
                try { result({{"content",call(given.at("name"), given.value("arguments", json::object()))}}); }
                catch (const std::exception &error) { result({{"content",json::array({text(error.what())})},{"isError",true}}); }
            } else answer({{"jsonrpc","2.0"},{"id",id},{"error",{{"code",-32601},{"message","Unknown method"}}}});
        }
    }

    int tools(const std::wstring &installation, bool tested) {
        service = installation;
        installed = !tested;
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        for (std::string line; std::getline(std::cin, line);) {
            auto message = json::parse(line, nullptr, false);
            // Notifications need nothing from us.
            if (!message.is_object() || !message.contains("id") || !message.contains("method")) continue;
            if (message["method"] == "tools/call") std::thread([message] { handle(message); }).detach();
            else handle(message);
        }
        ExitProcess(0);
    }
}
