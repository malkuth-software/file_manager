#include "file_manager/platform_paths.hpp"
#include "fixture_links.hpp"
#include "application.hpp"
#include "application_jobs.hpp"
#include "selected_path_text.hpp"

#include "gui_forms/gui_forms.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <unistd.h>

namespace file_manager {

class ApplicationInteractionProbe final {
  public:
    static void forget_entry(Application& application, const std::string& id) {
        application.entries_.erase(id);
    }
    static void post_worker(Application& application, std::function<void()> work) {
        application.post_worker(std::move(work));
    }
    static void post_operation(Application& application, std::function<void()> work) {
        application.post_operation(std::move(work));
    }
    static void navigate(Application& application, const std::filesystem::path& path) {
        application.request_navigation(path, true);
    }
    static void admit_fixture_navigation_root(Application& application,
                                               const std::filesystem::path& path) {
        const std::filesystem::path root = canonical_existing_directory(path);
        application.navigation_roots_.push_back(root);
    }
    static void attempt_protected_commands(Application& application) {
        application.capture_transfer(false);
        application.capture_transfer(true);
        application.paste_transfer();
        application.request_quarantine();
        application.request_quarantine();
        const std::optional<DirectoryEntry> source = application.selected_entry();
        if (source) {
            DirectoryEntry destination{};
            destination.path = application.location_ / "Documents";
            destination.identity = observe_identity(destination.path);
            destination.directory = true;
            application.request_internal_drop(*source, destination, false);
            application.request_internal_drop(*source, destination, true);
        }
    }
    static bool has_pending_transfer(const Application& application) {
        const bool pending = application.pending_transfer_.has_value();
        return pending;
    }
    static bool local_actions_available(const Application& application) {
        const bool available = application.local_action_scope_active();
        return available;
    }
    static void post_ui(Application& application, std::function<void()> work) {
        application.post_ui(std::move(work));
    }
    static std::size_t pending_ui_count(Application& application) {
        const std::lock_guard<std::mutex> lock(application.ui_mutex_);
        const std::size_t count = application.ui_queue_.size();
        return count;
    }
    static std::size_t pending_worker_count(Application& application) {
        const std::lock_guard<std::mutex> lock(application.worker_mutex_);
        const std::size_t count = application.worker_queue_.size();
        return count;
    }
    static std::uint64_t preview_generation(const Application& application) {
        const std::uint64_t generation = application.preview_generation_.load();
        return generation;
    }
    static void deliver_preview(Application& application, PreviewResult result,
                                std::string stable_id, const std::uint64_t generation) {
        application.apply_preview(std::move(result), std::move(stable_id), generation);
    }
    static std::uint64_t
    show_search_results(Application& application, std::string query,
                        std::vector<fileman::orchestrator::SearchResultInfo> results) {
        const std::uint64_t previous_generation = application.search_generation_.fetch_add(1U);
        const std::uint64_t generation = previous_generation + 1U;
        application.filter_ = query;
        (*application.search_box_).text = query;
        fileman::orchestrator::SearchPageInfo page{};
        page.terminal = "complete";
        page.source = "live";
        page.complete = true;
        page.results = std::move(results);
        PreparedSearchPage prepared = prepare_search_page(application.protected_root_, std::move(page));
        application.apply_engine_search(std::move(prepared), std::move(query), generation, false);
        return generation;
    }

    static std::uint64_t search_generation(const Application& application) {
        const std::uint64_t generation = application.search_generation_.load();
        return generation;
    }
    static void show_coverage_page(Application& application,
        fileman::orchestrator::SearchPageInfo page, const bool append, const bool criteria,
        std::shared_ptr<const SearchRequestContext> request = {}) {
        if (!append) application.search_generation_.fetch_add(1U);
        const std::uint64_t generation = application.search_generation_.load();
        application.criteria_showing_ = criteria;
        application.filter_ = "coverage";
        (*application.search_box_).text = "coverage";
        PreparedSearchPage prepared = prepare_search_page(application.protected_root_, std::move(page), {}, std::move(request));
        if (criteria) application.apply_engine_criteria(std::move(prepared), generation, append);
        else application.apply_engine_search(std::move(prepared), "coverage", generation, append);
    }
    static void advance_search_generation(Application& application) {
        application.search_generation_.fetch_add(1U);
    }
    static std::size_t source_count(const Application& application) {
        const std::size_t count = application.search_sources_.size();
        return count;
    }
    static gui_forms::CorrespondenceItem correspondence_for_path(const Application& application,
        const std::filesystem::path& path) {
        for (const Application::EntryMap::value_type& entry : application.entries_) {
            if (entry.second.path != path) continue;
            for (const gui_forms::CorrespondenceItem& item : (*application.correspondence_).items()) {
                if (item.stable_id == entry.first) return item;
            }
        }
        throw std::runtime_error("displayed correspondence path was not found");
    }
    // The copy owns its record; no UI map borrow survives the next publication.
    static SearchResultSource source_for_path(const Application& application,
        const std::filesystem::path& path) {
        for (const Application::EntryMap::value_type& item : application.entries_) {
            if (item.second.path == path) {
                const SearchResultSource source = application.search_sources_.at(item.first);
                return source;
            }
        }
        throw std::runtime_error("displayed search path was not found");
    }
    static void publish_root_directory(Application& application) {
        const std::uint64_t generation = application.requested_generation_.load();
        DirectorySnapshot snapshot = read_directory(application.protected_root_,
            application.protected_root_, {}, generation);
        application.apply_directory(std::move(snapshot), false);
    }
    static void deliver_obsolete_search(Application& application,
        fileman::orchestrator::SearchPageInfo page) {
        const std::uint64_t previous = application.search_generation_.fetch_add(1U);
        PreparedSearchPage prepared = prepare_search_page(application.protected_root_, std::move(page));
        application.apply_engine_search(std::move(prepared), "coverage", previous, false);
    }
    static void deliver_cancelled_search(Application& application, const bool criteria) {
        PreparedSearchPage prepared{};
        prepared.cancelled = true;
        const std::uint64_t generation = application.search_generation_.load();
        if (criteria) application.apply_engine_criteria(std::move(prepared), generation, false);
        else application.apply_engine_search(std::move(prepared), "coverage", generation, false);
    }
    static bool search_cancelled(const std::shared_ptr<Application>& application,
                                 const std::uint64_t generation) {
        const Application::SearchCancelled cancelled{application, generation};
        const bool result = cancelled();
        return result;
    }
    static void run_search_job(const std::shared_ptr<Application>& application,
                                const std::uint64_t generation, const bool criteria) {
        if (criteria) {
            Application::CriteriaWork work{};
            work.self = application;
            work.generation = generation;
            work.engine_root_id = "obsolete-fixture-root";
            work.maximum_results = 25U;
            work();
        } else {
            Application::SearchWork work{};
            work.self = application;
            work.generation = generation;
            work.engine_root_id = "obsolete-fixture-root";
            work.maximum_results = 25U;
            work.query = "obsolete";
            work();
        }
    }
    static bool search_showing(const Application& application) {
        return application.search_showing_;
    }
    static bool search_loading(const Application& application) {
        return application.search_loading_;
    }
    static void enter_criteria(Application& application) {
        application.search_generation_.fetch_add(1U);
        application.prepare_criteria_surface();
    }
    static std::optional<std::vector<fileman::orchestrator::SearchExactFilter>>
    criteria_filters(Application& application) {
        std::optional<std::vector<fileman::orchestrator::SearchExactFilter>> filters =
            application.criteria_filters();
        return filters;
    }
    static void add_criteria_module(Application& application) {
        application.add_criteria_module();
    }
    static void remove_criteria_module(Application& application, std::string_view module_id) {
        application.remove_criteria_module(module_id);
    }
    static std::uint64_t
    show_criteria_results(Application& application, std::string source,
                          std::optional<std::uint64_t> catalogue_generation,
                          std::vector<fileman::orchestrator::SearchResultInfo> results) {
        const std::uint64_t previous_generation = application.search_generation_.fetch_add(1U);
        const std::uint64_t generation = previous_generation + 1U;
        application.criteria_showing_ = true;
        application.criteria_loading_ = true;
        (*application.criteria_console_).visible = true;
        fileman::orchestrator::SearchPageInfo page{};
        page.terminal = "complete";
        page.source = std::move(source);
        page.complete = true;
        page.generation = catalogue_generation;
        page.results = std::move(results);
        PreparedSearchPage prepared = prepare_search_page(application.protected_root_, std::move(page));
        application.apply_engine_criteria(std::move(prepared), generation, false);
        return generation;
    }
    static bool criteria_showing(const Application& application) {
        return application.criteria_showing_;
    }
    static bool criteria_loading(const Application& application) {
        return application.criteria_loading_;
    }
    static void set_criteria_logically_showing(Application& application, bool showing) {
        application.criteria_showing_ = showing;
    }
    static const std::string& filter(const Application& application) {
        return application.filter_;
    }
    static bool settings_open(const Application& application) {
        return application.settings_open_;
    }
    static void install_settings_state(Application& application,
                                       fileman::orchestrator::SettingsSchemaInfo schema,
                                       fileman::orchestrator::SettingsSnapshotInfo snapshot) {
        application.settings_loading_ = false;
        application.apply_settings_state(std::move(schema), std::move(snapshot));
    }
    static void show_settings(Application& application) {
        application.show_settings();
    }
    static void reset_settings_page(Application& application) {
        application.reset_settings_page();
    }
    static std::shared_ptr<gui_forms::Command> command(const Application& application,
                                                       const std::string_view stable_id) {
        for (const std::shared_ptr<gui_forms::Command>& candidate : application.commands_) {
            if (candidate && (*candidate).stable_id() == stable_id) {
                return candidate;
            }
        }
        return nullptr;
    }
    static DirectoryEntry terminal_target(const Application& application) {
        DirectoryEntry target = application.terminal_target();
        return target;
    }
    static const std::filesystem::path& location(const Application& application) {
        return application.location_;
    }
    static std::uint64_t applied_generation(const Application& application) {
        return application.applied_generation_;
    }
    static void apply_sort(Application& application, std::string mode,
                           const gui_forms::ObjectSortDirection direction) {
        application.apply_object_sort(std::move(mode), direction);
    }
    static void include_hidden_entries(Application& application) {
        application.show_hidden_ = true;
        application.request_navigation(application.location_, false);
    }
    static bool sort_is(const Application& application, const std::string_view mode,
                         const gui_forms::ObjectSortDirection direction) {
        const bool matches = application.sort_mode_ == mode && application.sort_direction_ == direction;
        return matches;
    }
};

} // namespace file_manager

namespace {

class ApplicationStopGuard final {
  public:
    explicit ApplicationStopGuard(file_manager::Application& application)
        : application_(application) {}
    ~ApplicationStopGuard() {
        application_.stop();
    }
    ApplicationStopGuard(const ApplicationStopGuard&) = delete;
    ApplicationStopGuard& operator=(const ApplicationStopGuard&) = delete;

  private:
    file_manager::Application& application_;
};

using namespace std::chrono_literals;

void require(const bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

class TemporaryTree final {
  public:
    TemporaryTree() {
        const std::filesystem::path temporary_parent =
            std::filesystem::canonical(std::filesystem::temp_directory_path());
        const std::string fixture_name = "file-manager-application-interaction-" +
                                         std::to_string(static_cast<long long>(::getpid()));
        root_ = temporary_parent / fixture_name;
        quarantine_ = temporary_parent / (fixture_name + "-trash");
        require(
            root_.is_absolute() && root_.parent_path() == temporary_parent &&
                quarantine_.is_absolute() && quarantine_.parent_path() == temporary_parent,
            "generated fixture cleanup paths must remain directly inside the temporary directory");
        try {
            std::filesystem::remove_all(root_);
            std::filesystem::remove_all(quarantine_);
            std::filesystem::create_directories(root_ / "Documents" / "Nested");
            std::filesystem::create_directories(root_ / "Pictures" / "Album");
            std::filesystem::create_directories(quarantine_);
            std::ofstream root_file(root_ / "root.txt");
            root_file << "root\n";
            std::ofstream inside_file(root_ / "Documents" / "inside.txt");
            inside_file << "inside\n";
            root_file.close();
            inside_file.close();
            require(root_file.good() && inside_file.good(),
                    "fixture files must be written completely");
        } catch (...) {
            cleanup();
            throw;
        }
    }
    ~TemporaryTree() {
        cleanup();
    }
    TemporaryTree(const TemporaryTree&) = delete;
    TemporaryTree& operator=(const TemporaryTree&) = delete;

    [[nodiscard]] const std::filesystem::path& root() const noexcept {
        return root_;
    }
    [[nodiscard]] const std::filesystem::path& quarantine() const noexcept {
        return quarantine_;
    }

  private:
    void cleanup() noexcept {
        std::error_code root_error{};
        std::error_code quarantine_error{};
        std::filesystem::remove_all(root_, root_error);
        std::filesystem::remove_all(quarantine_, quarantine_error);
    }
    std::filesystem::path root_{};
    std::filesystem::path quarantine_{};
};

template <typename Predicate>
void require_eventually(file_manager::Application& application, Predicate predicate,
                        const char* message) {
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + 3s;
    while (!predicate()) {
        application.drain_ui();
        if (std::chrono::steady_clock::now() >= deadline) {
            throw std::runtime_error(message);
        }
        std::this_thread::sleep_for(1ms);
    }
    application.drain_ui();
}

// A property row's value as standard text, absent when the list has no such
// row; PropertyList answers in GUI.Forms' own Optional<String>.
std::optional<std::string> property_value(const gui_forms::PropertyList& properties,
                                          const std::string_view row_id) {
    const stxlib::Optional<gui_forms::String> value = properties.value(row_id);
    const gui_forms::String* const text = value.value();
    if (text == nullptr) return std::nullopt;
    return (*text).to_std_string();
}

bool has_object_named(const gui_forms::ObjectView& objects, const std::string_view name) {
    for (const gui_forms::ObjectViewItem& item : objects.items()) {
        if (item.name == name)
            return true;
    }
    return false;
}

std::string object_id(const gui_forms::ObjectView& objects, const std::string_view name) {
    for (const gui_forms::ObjectViewItem& item : objects.items()) {
        if (item.name == name)
            return item.stable_id;
    }
    return {};
}

std::string tree_id(const gui_forms::TreeView& tree, const std::string_view text) {
    for (const gui_forms::TreeViewItem& item : tree.items()) {
        if (item.text == text)
            return item.stable_id;
    }
    return {};
}

std::optional<gui_forms::TreeViewItem> tree_item(const gui_forms::TreeView& tree,
                                                 const std::string_view text) {
    for (const gui_forms::TreeViewItem& item : tree.items()) {
        if (item.text == text)
            return item;
    }
    return std::nullopt;
}

std::string breadcrumb_id(const gui_forms::BreadcrumbTrail& trail, const std::string_view text) {
    for (const gui_forms::BreadcrumbSegment& segment : trail.segments()) {
        if (segment.text == text)
            return segment.stable_id;
    }
    return {};
}

const gui_forms::SemanticNode* find_semantic(const std::vector<gui_forms::SemanticNode>& nodes,
                                             const std::string_view stable_id) {
    for (const gui_forms::SemanticNode& node : nodes) {
        if (node.stable_id == stable_id)
            return &node;
        if (const gui_forms::SemanticNode* found = find_semantic(node.children, stable_id)) {
            return found;
        }
    }
    return nullptr;
}
// The result points into `nodes`: a temporary semantic snapshot may not be passed.
const gui_forms::SemanticNode* find_semantic(std::vector<gui_forms::SemanticNode>&& nodes,
                                             std::string_view stable_id) = delete;

// Category lookup is deliberately shallow, matching the original menu-row search.
const gui_forms::SemanticNode*
find_menu_category(const std::vector<gui_forms::SemanticNode>& categories,
                   const std::string_view stable_id) {
    for (const gui_forms::SemanticNode& category : categories) {
        if (category.stable_id == stable_id) {
            return &category;
        }
    }
    return nullptr;
}
// The result points into `categories`: a temporary semantic snapshot may not be passed.
const gui_forms::SemanticNode*
find_menu_category(std::vector<gui_forms::SemanticNode>&& categories,
                   std::string_view stable_id) = delete;

bool has_action(const gui_forms::SemanticNode& node, const gui_forms::SemanticAction action) {
    const bool ready =
        std::find(node.actions.begin(), node.actions.end(), action) != node.actions.end();
    return ready;
}

void require_unique_semantic_ids(const std::vector<gui_forms::SemanticNode>& nodes,
                                 std::unordered_set<std::string>& identities) {
    for (const gui_forms::SemanticNode& node : nodes) {
        bool invalid_identity = node.stable_id.empty();
        if (!invalid_identity) {
            const std::pair<std::unordered_set<std::string>::iterator, bool> insertion =
                identities.insert(node.stable_id);
            invalid_identity = !insertion.second;
        }
        if (invalid_identity) {
            throw std::runtime_error(
                "semantic snapshot contains an empty or duplicate global stable ID: " +
                (node.stable_id.empty() ? std::string("<empty>") : node.stable_id));
        }
        require_unique_semantic_ids(node.children, identities);
    }
}

void require_unique_semantic_ids(gui_forms::Window& window) {
    std::unordered_set<std::string> identities{};
    const gui_forms::SemanticSnapshot snapshot = window.semantic_snapshot();
    require_unique_semantic_ids(snapshot.roots, identities);
}

void click(gui_forms::Window& window, const std::string_view stable_id) {
    const gui_forms::Control::Ptr control = window.find(stable_id);
    require(control != nullptr, "application click target must exist");
    const gui_forms::Rect bounds = (*control).absolute_bounds();
    const gui_forms::Point point{bounds.x + bounds.width * 0.5, bounds.y + bounds.height * 0.5};
    {
        const std::string diagnostic = "application click must route through retained hit testing";
        const bool pointer_handled = window.dispatch_pointer(
            {gui_forms::PointerAction::down, gui_forms::PointerButton::primary, point});
        require(pointer_handled, diagnostic);
        const bool pointer_handled_2 = window.dispatch_pointer(
            {gui_forms::PointerAction::up, gui_forms::PointerButton::primary, point});
        require(pointer_handled_2, diagnostic);
    }
}

class ImageRecordingPainter final : public gui_forms::Painter {
  public:
    void save() override {}
    void restore() override {}
    void translate(gui_forms::Point) override {}
    void clip_rect(gui_forms::Rect) override {}
    void fill_rect(const gui_forms::Rect bounds, const gui_forms::Color color) override {
        if (color == tracked_surface_color && bounds.width == tracked_surface_size.width &&
            bounds.height == tracked_surface_size.height) {
            ++tracked_operation_order;
            tracked_surface_fill_order = tracked_operation_order;
        }
    }
    void stroke_rect(gui_forms::Rect, gui_forms::Color, double) override {}
    void draw_line(gui_forms::Point, gui_forms::Point, gui_forms::Color, double) override {
        ++lines;
    }
    void draw_text_utf8(gui_forms::Point, std::string_view text, gui_forms::FontSpec,
                        gui_forms::Color color) override {
        if (!text.empty()) {
            ++text_runs;
            text_color = color;
            if (text.find("A&B && C&D") != std::string_view::npos) literal_ampersands = true;
        }
    }
    void draw_image(gui_forms::ImageId image, gui_forms::Rect, double) override {
        ++images;
        if (image == tracked_image) {
            ++tracked_image_draws;
            ++tracked_operation_order;
            tracked_image_order = tracked_operation_order;
        }
    }

    std::size_t images{};
    std::size_t lines{};
    std::size_t text_runs{};
    bool literal_ampersands{};
    gui_forms::ImageId tracked_image{};
    std::size_t tracked_image_draws{};
    gui_forms::Color tracked_surface_color{};
    gui_forms::Size tracked_surface_size{};
    std::size_t tracked_operation_order{};
    std::size_t tracked_surface_fill_order{};
    std::size_t tracked_image_order{};
    gui_forms::Color text_color{};
};

void host_noop() {}

// The poll borrows controls owned by the window for this synchronous wait only.
struct TextPreviewReady final {
    const gui_forms::Label& text;
    bool operator()() const {
        const bool ready = text.visible.read() && text.text.read().starts_with("root");
        return ready;
    }
};

struct ImagePreviewReady final {
    const gui_forms::PictureBox& picture;
    bool operator()() const {
        const bool ready = picture.visible.read() && picture.has_valid_image();
        return ready;
    }
};

struct UnavailablePreviewReady final {
    const gui_forms::Label& text;
    bool operator()() const {
        const bool ready = text.visible.read() && text.text.read().starts_with("Preview is not available");
        return ready;
    }
};

void require_preview_uses_surface(const gui_forms::Control& content,
                                  const gui_forms::Control& surface) {
    const gui_forms::Rect body = content.absolute_bounds();
    const gui_forms::Rect available = surface.absolute_bounds();
    require(available.contains(body) && body.width >= available.width - 20.0 &&
        body.height >= available.height - 20.0 && body.x >= available.x + 6.0 &&
        body.y >= available.y + 6.0,
        "preview body must use its padded surface: body=" + std::to_string(body.width) + "x" +
        std::to_string(body.height) + " surface=" + std::to_string(available.width) + "x" +
        std::to_string(available.height));
}

// Application stores the bound observer. Stop clears host callbacks and joins the worker before
// state dies, including assertion unwinding. Wake is deliberately inert in this headless test.
class HostCloseObservation final {
  public:
    explicit HostCloseObservation(file_manager::Application& application)
        : application_(application) {}
    ~HostCloseObservation() {
        application_.stop();
    }
    HostCloseObservation(const HostCloseObservation&) = delete;
    HostCloseObservation& operator=(const HostCloseObservation&) = delete;
    void request_close() {
        ++close_requests;
    }
    std::size_t close_requests{};

  private:
    file_manager::Application& application_;
};

// Tokens are declared after this listener and disconnect before its storage dies.
// Emission is synchronous; recording neither emits another event nor disposes a control.
// Allocation failure propagates to the test boundary and unwinds those tokens.
struct CommandTraceListener final {
    std::vector<gui_forms::CommandInvocation> invocations{};
    void record(const gui_forms::CommandInvocation& invocation) {
        invocations.push_back(invocation);
    }
};

// Polling borrows fixture state only during the synchronous require_eventually call.
struct ObjectNamed final {
    const gui_forms::ObjectView& objects;
    std::string_view name{};
    bool operator()() const {
        const bool present = has_object_named(objects, name);
        return present;
    }
};

std::string rect_text(const gui_forms::Rect& value) {
    const std::string result = std::to_string(value.x) + "," + std::to_string(value.y) + "," +
                               std::to_string(value.width) + "," + std::to_string(value.height);
    return result;
}

std::string rect_text(const gui_forms::Control::Ptr& control) {
    if (!control) {
        return "absent";
    }
    const gui_forms::Rect bounds = (*control).committed_arranged_bounds();
    const std::string result = rect_text(bounds);
    return result;
}

bool is_folder_item(const gui_forms::ObjectViewItem& item) {
    const bool folder = item.description == "Folder";
    return folder;
}

const gui_forms::InstrumentModuleSpec*
find_modified_module(const std::vector<gui_forms::InstrumentModuleSpec>& modules) {
    for (const gui_forms::InstrumentModuleSpec& module : modules) {
        if (module.stable_id == "fm.criteria.modified") {
            return &module;
        }
    }
    return nullptr;
}
// The result points into `modules`: a temporary module list may not be passed.
const gui_forms::InstrumentModuleSpec*
find_modified_module(std::vector<gui_forms::InstrumentModuleSpec>&& modules) = delete;

bool has_object_menu_rows(gui_forms::Window& window, const std::array<std::string_view, 12>& rows) {
    for (const std::string_view row : rows) {
        const std::string identity = "fm.context.object.popup.row." + std::string(row);
        const gui_forms::Control::Ptr control = window.find(identity);
        if (!control) {
            return false;
        }
    }
    return true;
}

// The context outlives the stop guard, so assertion unwinding revokes queued
// borrowed callbacks and joins the worker before destroying their target.
struct StopDuringDrainObservation final {
    file_manager::Application& application;
    bool first_completed{};
    bool second_ran{};
    bool late_ran{};

    void stop_from_first() {
        application.stop();
        first_completed = true;
    }
    void observe_second() {
        second_ran = true;
    }
    void observe_late() {
        late_ran = true;
    }
};

void test_stop_during_ui_drain_revokes_remaining_callbacks() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false,
                                                    std::string{});
    StopDuringDrainObservation observation{*application};
    ApplicationStopGuard stop_guard(*application);

    // No host binding: only these two callbacks enter the UI queue. Both must
    // move into drain_ui's local pending queue before the first callback stops.
    file_manager::ApplicationInteractionProbe::post_ui(
        *application, std::bind_front(&StopDuringDrainObservation::stop_from_first, &observation));
    file_manager::ApplicationInteractionProbe::post_ui(
        *application, std::bind_front(&StopDuringDrainObservation::observe_second, &observation));
    require(file_manager::ApplicationInteractionProbe::pending_ui_count(*application) == 2U,
            "stop-during-drain fixture must queue both named callbacks before dispatch");
    (*application).drain_ui();
    require(observation.first_completed,
            "first UI callback must finish stop without abandoning its own invocation");
    require(!observation.second_ran,
            "stop during UI drain must revoke the remaining locally pending callback");

    file_manager::ApplicationInteractionProbe::post_ui(
        *application, std::bind_front(&StopDuringDrainObservation::observe_late, &observation));
    require(file_manager::ApplicationInteractionProbe::pending_ui_count(*application) == 0U,
            "post_ui after stop must reject work instead of retaining a borrowed callback");
    (*application).drain_ui();
    require(!observation.second_ran && !observation.late_ran,
            "subsequent UI drain must execute neither revoked nor post-stop callbacks");
}

void test_application_controls_navigate_real_directories() {
    TemporaryTree tree_fixture{};
    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(tree_fixture.root(), std::nullopt, false,
                                                    std::string{});
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);

    std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    std::shared_ptr<gui_forms::TreeView> tree =
        std::dynamic_pointer_cast<gui_forms::TreeView>((*window).find("fm.navigation.tree"));
    std::shared_ptr<gui_forms::BreadcrumbTrail> breadcrumb =
        std::dynamic_pointer_cast<gui_forms::BreadcrumbTrail>((*window).find("fm.path.breadcrumb"));
    std::shared_ptr<gui_forms::TextBox> path_editor =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.path.editor"));
    require(objects && tree && breadcrumb && path_editor,
            "application must install its real navigation controls");
    struct LaunchRootEnumerated final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        bool operator()() const {
            const bool ready =
                has_object_named(*objects, "Documents") && has_object_named(*objects, "root.txt");
            return ready;
        }
    };
    require_eventually(*application, LaunchRootEnumerated{objects},
                       "application must enumerate the admitted launch root");
    require((*breadcrumb).children().size() == 1U && (*breadcrumb).editor() == path_editor &&
                (*breadcrumb).segments().size() == 1U &&
                (*breadcrumb).segments().front().text == tree_fixture.root().filename().string(),
            "application path host must retain one trail/editor identity rather than rebuilding "
            "buttons");

    const gui_forms::Control::Ptr empty_preview = (*window).find(
        "file-manager-app.shell.workspace.selection.inspector.facts.preview.surface");
    const gui_forms::Control::Ptr empty_properties = (*window).find("fm.selection.properties");
    require(empty_preview && empty_properties && !(*empty_preview).visible.read() &&
                !(*empty_properties).visible.read(),
            "no selection must retain a compact prompt without an empty preview or editable facts");
    const std::shared_ptr<gui_forms::MenuStrip> readable_menu =
        std::dynamic_pointer_cast<gui_forms::MenuStrip>((*window).find("fm.application.menu"));
    const std::shared_ptr<gui_forms::PropertyList> readable_properties =
        std::dynamic_pointer_cast<gui_forms::PropertyList>(empty_properties);
    require(readable_menu && (*readable_menu).font.read().size == 13.0 && readable_properties &&
                (*readable_properties).font.read().size == 13.0 &&
                (*readable_properties).row_height.read() >= 30.0 && (*breadcrumb).font.read().size == 13.0 &&
                (*breadcrumb).appearance.read() == gui_forms::BreadcrumbAppearance::raised &&
                (*tree).font.read().size == 13.0 && (*tree).item_height.read() >= 26.0 &&
                (*objects).font.read().size == 13.0 && (*objects).details_row_height.read() >= 28.0,
            "folder content must use readable fonts and row targets");

    const std::optional<gui_forms::TreeViewItem> admitted_root =
        tree_item(*tree, tree_fixture.root().filename().string());
    const std::optional<gui_forms::TreeViewItem> initial_documents = tree_item(*tree, "Documents");
    const std::optional<gui_forms::TreeViewItem> initial_pictures = tree_item(*tree, "Pictures");
    require(admitted_root.has_value(), "tree must retain the explicit admitted root");
    require((*admitted_root).depth == 0U, "admitted tree root must remain at depth zero");
    require((*admitted_root).expanded, "active admitted tree root must be expanded");
    require(initial_documents.has_value() && initial_pictures.has_value(),
            "expanded admitted tree root must retain first-level folders");
    require((*initial_documents).depth == 1U && (*initial_pictures).depth == 1U,
            "first-level tree folders must remain at depth one");
    require(!tree_item(*tree, "Home").has_value() && !tree_item(*tree, "Volumes").has_value(),
            "one root mode must not concatenate unrelated peer trees");
    const std::shared_ptr<gui_forms::Button> root_mode =
        std::dynamic_pointer_cast<gui_forms::Button>((*window).find("fm.navigation.root-mode"));
    (*window).perform_layout();
    require(root_mode && (*root_mode).text.read() == tree_fixture.root().filename().string(),
            "tree header must expose the active honest root mode");
    const gui_forms::Control::Ptr tree_header =
        (*window).find("file-manager-app.shell.workspace.sidebar.header");
    const gui_forms::Control::Ptr tree_root_mode_host =
        (*window).find("file-manager-app.shell.workspace.sidebar.header.root-mode-host");
    const gui_forms::Control::Ptr tree_caption =
        (*window).find("file-manager-app.shell.workspace.sidebar.header.label");
    const bool one_tree_header_band =
        tree_header && tree_root_mode_host && tree_caption &&
        (*root_mode).parent() == tree_root_mode_host &&
        (*tree_root_mode_host).parent() == tree_header && (*tree_caption).parent() == tree_header &&
        (*tree_header).committed_arranged_bounds().height == 27.0 &&
        (*root_mode).committed_arranged_bounds().width == 112.0 &&
        (*root_mode).committed_arranged_bounds().height == 27.0 &&
        (*root_mode).committed_arranged_bounds().y == (*tree_caption).committed_arranged_bounds().y;
    if (!one_tree_header_band) {
        throw std::runtime_error(
            "folder caption and root-mode disclosure must share one compact header band: header=" +
            rect_text(tree_header) + " caption=" + rect_text(tree_caption) +
            " mode=" + rect_text(root_mode));
    }
#if !defined(__APPLE__)
    const std::string volume_menu_id = "fm.navigation.root-mode-menu.popup.row.admitted.0";
    const std::string launch_menu_id = "fm.navigation.root-mode-menu.popup.row.admitted." +
                                       std::to_string(file_manager::local_volume_roots().size());
#else
    const std::string volume_menu_id = "fm.navigation.root-mode-menu.popup.row.volumes";
    const std::string launch_menu_id = "fm.navigation.root-mode-menu.popup.row.admitted.0";
#endif
    {
        const std::string diagnostic =
            "tree root mode menu must keep Home and actual filesystem roots immediately available";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.navigation.root-mode", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.navigation.root-mode-menu.popup.row.home") != nullptr &&
                    (*window).find(volume_menu_id) != nullptr,
                diagnostic);
    }
    {
        const std::string diagnostic =
            "tree root mode must switch through its retained menu command";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.navigation.root-mode-menu.popup.row.home", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct HomeTreeReady final {
        const std::shared_ptr<gui_forms::TreeView>& tree;
        const std::shared_ptr<gui_forms::Button>& root_mode;
        bool operator()() const {

            const std::optional<gui_forms::TreeViewItem> home = tree_item(*tree, "Home");
            const bool ready = home && (*home).depth == 0U && (*root_mode).text.read() == "Home";
            return ready;
        }
    };
    require_eventually(*application, HomeTreeReady{tree, root_mode},
                       "Home mode switch must expose one honest Home-rooted tree");
    {
        const std::string diagnostic =
            "explicit protected root must remain an immediate honest mode";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.navigation.root-mode", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 =
            (*window).perform_semantic_action(launch_menu_id, gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
    }
    struct DocumentsTreeRestored final {
        const std::shared_ptr<gui_forms::TreeView>& tree;
        bool operator()() const {
            const bool ready = tree_item(*tree, "Documents").has_value();
            return ready;
        }
    };
    require_eventually(*application, DocumentsTreeRestored{tree},
                       "returning to the admitted root mode must restore its retained children");

    const std::optional<gui_forms::TreeViewItem> restored_pictures = tree_item(*tree, "Pictures");
    {
        const std::string diagnostic = "collapsed folder row must expose retained expansion";
        require(restored_pictures.has_value(), diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*restored_pictures).stable_id, gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    struct AlbumTreeExpanded final {
        const std::shared_ptr<gui_forms::TreeView>& tree;
        bool operator()() const {

            const std::optional<gui_forms::TreeViewItem> album = tree_item(*tree, "Album");
            const bool ready = album && (*album).depth == 2U;
            return ready;
        }
    };
    require_eventually(*application, AlbumTreeExpanded{tree},
                       "expanding a tree row must enumerate and retain its real children");

    const std::string documents = object_id(*objects, "Documents");
    {
        const std::string diagnostic = "folder selection must route into the factual inspector";
        require(!documents.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(documents, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
    }
    const std::shared_ptr<gui_forms::Button> preview_house_icon =
        std::dynamic_pointer_cast<gui_forms::Button>(
            (*window).find("fm.inspector.preview.house-icon"));
    const gui_forms::Control::Ptr preview_glyph = (*window).find(
        "file-manager-app.shell.workspace.selection.inspector.facts.preview.surface.glyph");
    struct FolderPreviewReady final {
        const std::shared_ptr<gui_forms::Button>& preview_house_icon;
        const gui_forms::Control::Ptr& preview_glyph;
        bool operator()() const {

            const bool ready =
                preview_house_icon && (*preview_house_icon).visible.read() &&
                (*preview_house_icon).image_key() == "folder" &&
                (*preview_house_icon).image_list() &&
                (*(*preview_house_icon).image_list()).image_size() == gui_forms::Size{72.0, 72.0} &&
                preview_glyph && !(*preview_glyph).visible.read();
            return ready;
        }
    };
    require_eventually(*application, FolderPreviewReady{preview_house_icon, preview_glyph},
                       "directory inspection must use a large House material object instead of a "
                       "textual DIR card");
    (*window).perform_layout();
    require((*preview_house_icon).committed_arranged_bounds().width == 72.0 &&
                (*preview_house_icon).committed_arranged_bounds().height == 72.0,
            "visible directory material art must retain its exact inspector geometry");
    ImageRecordingPainter preview_painter{};
    (*preview_house_icon).on_paint(preview_painter, {0.0, 0.0, 72.0, 72.0});
    require(preview_painter.images == 1U,
            "directory inspector fallback must emit one native House image draw");
    {
        const std::string diagnostic = "object activation must route to directory navigation";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(documents, gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct DocumentsOpened final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        bool operator()() const {
            const bool ready =
                has_object_named(*objects, "inside.txt") && !has_object_named(*objects, "root.txt");
            return ready;
        }
    };
    require_eventually(*application, DocumentsOpened{objects},
                       "object activation must display the real child directory");

    const std::string root_crumb =
        breadcrumb_id(*breadcrumb, tree_fixture.root().filename().string());
    {
        const std::string diagnostic =
            "root breadcrumb segment must activate through its stable virtual identity";
        require(!root_crumb.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_crumb, gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(
        *application, ObjectNamed{*objects, "root.txt"},
        "breadcrumb root activation must navigate through ordinary history authority");

    {
        const std::string diagnostic =
            "breadcrumb terminal actuator must reveal its owned exact-path editor";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).edit_stable_id(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require((*breadcrumb).editing.read() && (*path_editor).visible.read(), diagnostic);
    }
    const std::chrono::steady_clock::time_point initial_preview_deadline =
        std::chrono::steady_clock::now() + 3s;
    for (;;) {
        (*application).drain_ui();
        const std::shared_ptr<gui_forms::Label> preview =
            std::dynamic_pointer_cast<gui_forms::Label>(
                (*window).find("fm.path.resolution-preview"));
        const gui_forms::Control::Ptr list = (*window).find("fm.path.suggestions.list");
        if (preview && (*preview).text.read().starts_with("Resolved: ") && list)
            break;
        if (std::chrono::steady_clock::now() >= initial_preview_deadline) {
            const gui_forms::Control::Ptr layer = (*window).find("fm.path.suggestions.layer");
            throw std::runtime_error("direct path mode must publish a factual canonical preview "
                                     "and bounded local suggestions: editing=" +
                                     std::to_string((*breadcrumb).editing.read()) +
                                     " editor=" + std::string((*path_editor).text.read()) + " preview=" +
                                     (preview ? (*preview).text.read() : std::string("<absent>")) +
                                     " list=" + std::to_string(static_cast<bool>(list)) +
                                     " layer=" + std::to_string(static_cast<bool>(layer)));
        }
        std::this_thread::sleep_for(1ms);
    }
    const gui_forms::Control::Ptr initial_popup_layer = (*window).find("fm.path.suggestions.layer");
    require(initial_popup_layer && (*window).focused_control() == path_editor,
            "suggestion popup must preserve inline editor focus");
    (*path_editor).select_all();
    {
        const std::string diagnostic =
            "typed prefix must update the inline editor before suggestion refresh";
        const bool text_handled = (*window).dispatch_text({"Doc"});
        require(text_handled, diagnostic);
    }
    struct DocumentsSuggestionReady final {
        const std::unique_ptr<gui_forms::Window>& window;
        bool operator()() const {

            const std::shared_ptr<gui_forms::ListBox> list =
                std::dynamic_pointer_cast<gui_forms::ListBox>(
                    (*window).find("fm.path.suggestions.list"));
            const bool ready =
                list && !(*list).items.read().empty() && (*list).items.read().front() == "Documents";
            return ready;
        }
    };
    require_eventually(*application, DocumentsSuggestionReady{window},
                       "generation-tagged suggestions must converge on the latest typed prefix");
    {
        const std::string diagnostic =
            "Tab must accept the active canonical directory suggestion without navigating";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::tab});
        require(key_handled, diagnostic);
        require((*path_editor).text.read() == (tree_fixture.root() / "Documents").string() &&
                    (*breadcrumb).editing.read(),
                diagnostic);
    }
    struct DocumentsResolutionReady final {
        const std::unique_ptr<gui_forms::Window>& window;
        const TemporaryTree& tree_fixture;
        bool operator()() const {

            const std::shared_ptr<gui_forms::Label> preview =
                std::dynamic_pointer_cast<gui_forms::Label>(
                    (*window).find("fm.path.resolution-preview"));
            const bool ready =
                preview &&
                (*preview).text.read() == "Resolved: " + (tree_fixture.root() / "Documents").string();
            return ready;
        }
    };
    require_eventually(*application, DocumentsResolutionReady{window, tree_fixture},
                       "Tab-filled value must refresh canonical resolution preview");
    {
        const std::string diagnostic =
            "Escape with suggestion popup must roll back the whole path edit and close the popup";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        require(!(*breadcrumb).editing.read() && (*path_editor).text.read() == tree_fixture.root().string() &&
                    (*window).find("fm.path.suggestions.layer") == nullptr,
                diagnostic);
    }

    {
        const std::string diagnostic = "path editor must reopen after popup Escape rollback";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).edit_stable_id(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    (*path_editor).select_all();
    {
        const std::string diagnostic = "pointer completion requires a fresh matching prefix";
        const bool text_handled = (*window).dispatch_text({"Doc"});
        require(text_handled, diagnostic);
    }
    struct PointerSuggestionReady final {
        const std::unique_ptr<gui_forms::Window>& window;
        bool operator()() const {

            const std::shared_ptr<gui_forms::ListBox> list =
                std::dynamic_pointer_cast<gui_forms::ListBox>(
                    (*window).find("fm.path.suggestions.list"));
            const bool ready =
                list && !(*list).items.read().empty() && (*list).items.read().front() == "Documents";
            return ready;
        }
    };
    require_eventually(*application, PointerSuggestionReady{window},
                       "pointer completion requires one visible Documents suggestion");
    const std::shared_ptr<gui_forms::ListBox> suggestion_list =
        std::dynamic_pointer_cast<gui_forms::ListBox>((*window).find("fm.path.suggestions.list"));
    const std::vector<gui_forms::SemanticNode> suggestion_nodes =
        (*suggestion_list).semantic_virtual_children();
    require(!suggestion_nodes.empty(),
            "pointer completion fixture must publish a concrete suggestion row");
    const gui_forms::Rect suggestion_bounds = suggestion_nodes.front().bounds;
    const gui_forms::Point suggestion_center{suggestion_bounds.x + suggestion_bounds.width * 0.5,
                                             suggestion_bounds.y + suggestion_bounds.height * 0.5};
    {
        const std::string diagnostic =
            "one ordinary suggestion click must fill the editor once and preserve inline focus";
        const bool pointer_handled = (*window).dispatch_pointer(
            {gui_forms::PointerAction::down, gui_forms::PointerButton::primary, suggestion_center});
        require(pointer_handled, diagnostic);
        const bool pointer_handled_2 = (*window).dispatch_pointer(
            {gui_forms::PointerAction::up, gui_forms::PointerButton::primary, suggestion_center});
        require(pointer_handled_2, diagnostic);
        require((*path_editor).text.read() == (tree_fixture.root() / "Documents").string() &&
                    (*breadcrumb).editing.read() && (*window).focused_control() == path_editor,
                diagnostic);
    }
    {
        const std::string diagnostic =
            "pointer-filled edit must remain cancellable as one path transaction";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        require(!(*breadcrumb).editing.read(), diagnostic);
    }

    {
        const std::string diagnostic = "path editor must reopen after pointer completion rollback";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).edit_stable_id(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
#if defined(_WIN32)
    const DWORD drive_mask = GetLogicalDrives();
    std::string unadmitted_path{};
    for (int drive = 25; drive >= 0; --drive) {
        if ((drive_mask & (1UL << drive)) == 0) {
            unadmitted_path =
                std::string(1, static_cast<char>('A' + drive)) + ":/unadmitted-file-manager-root";
            break;
        }
    }
    require(!unadmitted_path.empty(), "fixture needs one unused drive letter");
    (*path_editor).text = unadmitted_path;
#else
    (*path_editor).text = "/definitely/not/an/admitted/file-manager/root";
#endif
    struct InvalidPathResolved final {
        const std::unique_ptr<gui_forms::Window>& window;
        bool operator()() const {

            const std::shared_ptr<gui_forms::Label> preview =
                std::dynamic_pointer_cast<gui_forms::Label>(
                    (*window).find("fm.path.resolution-preview"));
#if defined(__linux__)
            // The real '/' root is admitted on Linux. This spelling is inside
            // that scope but missing; it must not be mislabeled out-of-scope.
            const bool ready = preview && (*preview).text.read().starts_with("Unavailable: ");
            return ready;
#else
            const bool ready = preview && (*preview).text.read().starts_with("Not admitted: ");
            return ready;
#endif
        }
    };
    require_eventually(
        *application, InvalidPathResolved{window},
        "invalid spelling must complete resolution asynchronously and publish its actual failure");
#if defined(__linux__)
    {
        const std::string diagnostic = "missing Linux path must finish its edit transaction";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
        require(!(*breadcrumb).editing(), diagnostic);
    }
    struct MissingPathRolledBack final {
        const std::unique_ptr<gui_forms::Window>& window;
        const std::shared_ptr<gui_forms::TextBox>& path_editor;
        const TemporaryTree& tree_fixture;
        bool operator()() const {

            const std::shared_ptr<gui_forms::Label> status =
                std::dynamic_pointer_cast<gui_forms::Label>(
                    (*window).find("file-manager-app.shell.status.ready"));
            const bool ready = (*path_editor).text.read() == tree_fixture.root().string() && status &&
                               (*status).text.read() == "Location unavailable";
            return ready;
        }
    };
    require_eventually(
        *application, MissingPathRolledBack{window, path_editor, tree_fixture},
        "missing Linux path must retain the previous location after asynchronous failure");
#else
    {
        const std::string diagnostic =
            "inadmissible direct path must roll back without changing location";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
        require(!(*breadcrumb).editing.read() && (*path_editor).text.read() == tree_fixture.root().string(),
                diagnostic);
    }
    const std::shared_ptr<gui_forms::Label> status_ready =
        std::dynamic_pointer_cast<gui_forms::Label>(
            (*window).find("file-manager-app.shell.status.ready"));
    require(status_ready && (*status_ready).text.read() == "Location not admitted",
            "invalid path rollback must remain explicit in the status surface");
#endif

    {
        const std::string diagnostic = "path editor must be reusable after invalid input";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).edit_stable_id(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    (*path_editor).text = "uncommitted-click-away";
    const gui_forms::Control::Ptr click_away_surface =
        (*window).find("file-manager-app.shell.title");
    require(click_away_surface != nullptr && !(*click_away_surface).focusable.read(),
            "click-away fixture must be a visible non-focusable retained surface");
    const gui_forms::Rect click_away_bounds = (*click_away_surface).absolute_bounds();
    const bool click_away_handled =
        (*window).dispatch_pointer({gui_forms::PointerAction::down,
                                    gui_forms::PointerButton::primary,
                                    {click_away_bounds.x + click_away_bounds.width * 0.5,
                                     click_away_bounds.y + click_away_bounds.height * 0.5}});
    static_cast<void>(click_away_handled);
    if ((*breadcrumb).editing.read() || (*path_editor).text.read() != tree_fixture.root().string()) {
        throw std::runtime_error("primary click on a non-focusable outside surface must roll back "
                                 "path editing: editing=" +
                                 std::to_string((*breadcrumb).editing.read()) +
                                 " text=" + std::string((*path_editor).text.read()) +
                                 " outside-bounds=" + std::to_string(click_away_bounds.x) + "," +
                                 std::to_string(click_away_bounds.y) + "," +
                                 std::to_string(click_away_bounds.width) + "," +
                                 std::to_string(click_away_bounds.height));
    }

    {
        const std::string diagnostic = "direct path mode must reopen after click-away rollback";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).edit_stable_id(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    (*path_editor).text = "Documents";
    {
        const std::string diagnostic =
            "relative direct path commit must route through the retained editor";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct RelativeDocumentsOpened final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<gui_forms::BreadcrumbTrail>& breadcrumb;
        bool operator()() const {
            const bool ready =
                has_object_named(*objects, "inside.txt") && (*breadcrumb).segments().size() == 2U;
            return ready;
        }
    };
    require_eventually(*application, RelativeDocumentsOpened{objects, breadcrumb},
                       "relative direct path must resolve from the current admitted location");

    const std::string nested_object = object_id(*objects, "Nested");
    {
        const std::string diagnostic =
            "overflow fixture requires real navigation to a deeper folder";
        require(!nested_object.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(nested_object, gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct NestedBreadcrumbReady final {
        const std::shared_ptr<gui_forms::BreadcrumbTrail>& breadcrumb;
        bool operator()() const {
            const bool ready = (*breadcrumb).segments().size() == 3U &&
                               (*breadcrumb).segments().back().text == "Nested";
            return ready;
        }
    };
    require_eventually(
        *application, NestedBreadcrumbReady{breadcrumb},
        "deep navigation must rebuild the breadcrumb model with stable path identities");
    const gui_forms::Rect ordinary_breadcrumb_bounds = (*breadcrumb).committed_arranged_bounds();
    (*breadcrumb)
        .arrange({ordinary_breadcrumb_bounds.x, ordinary_breadcrumb_bounds.y, 160.0,
                  ordinary_breadcrumb_bounds.height});
    require((*breadcrumb).committed_arranged_bounds().width == 160.0 &&
                !(*breadcrumb).hidden_segment_ids().empty(),
            "constrained application breadcrumb must expose exact hidden path identities");
    const std::string hidden_id((*breadcrumb).hidden_segment_ids().front());
    {
        const std::string diagnostic =
            "breadcrumb overflow must open a real retained menu for hidden exact paths";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).overflow_stable_id(), gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.path.overflow-menu.popup.row." + hidden_id) != nullptr,
                diagnostic);
    }
    {
        const std::string diagnostic =
            "hidden breadcrumb path must remain operational through its menu row";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.path.overflow-menu.popup.row." + hidden_id, gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct OverflowDocumentsOpened final {
        const std::shared_ptr<gui_forms::BreadcrumbTrail>& breadcrumb;
        bool operator()() const {
            const bool ready = (*breadcrumb).segments().size() == 2U &&
                               (*breadcrumb).segments().back().text == "Documents";
            return ready;
        }
    };
    require_eventually(*application, OverflowDocumentsOpened{breadcrumb},
                       "overflow menu activation must navigate to the exact hidden path");
    (*window).perform_layout();

    const std::string final_root_crumb =
        breadcrumb_id(*breadcrumb, tree_fixture.root().filename().string());
    {
        const std::string diagnostic =
            "breadcrumb root must remain stable after overflow projection";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(final_root_crumb, gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(
        *application, ObjectNamed{*objects, "root.txt"},
        "breadcrumb must restore the root before ordinary navigation regression checks");

    const std::string documents_after_path = object_id(*objects, "Documents");
    {
        const std::string diagnostic =
            "object navigation must remain available after breadcrumb interactions";
        require(!documents_after_path.empty(), diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            documents_after_path, gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(
        *application, ObjectNamed{*objects, "inside.txt"},
        "object navigation must still reach Documents after breadcrumb interactions");
    {
        const std::string diagnostic = "Up must be an invokable retained command";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.location.navigation.up", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "root.txt"},
                       "Up must return to the active admitted root");

    {
        const std::string diagnostic = "Back must be an invokable retained command";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.location.navigation.back", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "inside.txt"},
                       "Back must restore the previous real directory");
    {
        const std::string diagnostic = "Forward must be an invokable retained command";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.location.navigation.forward", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "root.txt"},
                       "Forward must restore the next real directory");

    const std::string documents_tree = tree_id(*tree, "Documents");
    {
        const std::string diagnostic =
            "tree selection must route through the public retained action";
        require(!documents_tree.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(documents_tree, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "inside.txt"},
                       "one tree selection must navigate without requiring a double-click");
    const std::optional<gui_forms::TreeViewItem> nested = tree_item(*tree, "Nested");
    require(nested && (*nested).depth == 2U && (*tree).selected_id.read() == documents_tree,
            "current ancestry must remain hierarchical and select its folder row");

    (*application).stop();
}

void test_details_headers_sort_without_opening_objects() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false, std::string{});
    ApplicationStopGuard stop_guard(*application);
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>((*window).find("fm.objects.current-folder"));
    require(objects != nullptr, "Details fixture needs the real object control");
    struct DetailsReady final {
        const gui_forms::ObjectView& objects;
        bool operator()() const {
            const bool ready = has_object_named(objects, "root.txt") && has_object_named(objects, "Documents");
            return ready;
        }
    };
    require_eventually(*application, DetailsReady{*objects}, "Details fixture must enumerate");
    const std::shared_ptr<gui_forms::Command> details =
        file_manager::ApplicationInteractionProbe::command(*application, "view.details");
    require(details != nullptr, "Details command must be available");
    const bool changed_view = (*details).execute("test.details.headers");
    require(changed_view && (*objects).details_columns().size() == 4U,
            "Details must publish four real headers");
    const std::array<std::string_view, 4> labels{"Name", "Type", "Size", "Date modified"};
    for (std::size_t index = 0U; index < labels.size(); ++index) {
        require((*objects).details_columns()[index].label == labels[index],
                "Details header labels must describe their factual cells");
    }
    const std::string document_id = object_id(*objects, "Documents");
    (*window).resize({1024.0, 674.0});
    (*window).perform_layout();
    double total_width = 0.0;
    for (const gui_forms::ObjectDetailsColumn& column : (*objects).details_columns()) {
        total_width += column.width;
    }
    require(total_width * (*objects).effective_text_scale() <= (*objects).committed_arranged_bounds().width - 7.9,
        "all four initial Details columns must fit the ordinary Mac desktop viewport");
    const double unscaled_name_width = (*objects).details_columns().front().width;
    gui_forms::PresentationSettings presentation = (*window).presentation_settings();
    presentation.text_scale = 1.1;
    (*window).set_presentation_settings(presentation);
    (*window).perform_layout();
    require((*objects).details_columns().front().width < unscaled_name_width,
        "text scale changes must refit automatic logical widths even without a pane resize");
    presentation.text_scale = 1.0;
    (*window).set_presentation_settings(presentation);
    (*window).perform_layout();
    (*objects).selected_id = document_id;
    (*objects).set_details_column_width({"name"}, 310.0);
    (*window).resize({1100.0, 674.0});
    (*window).perform_layout();
    require((*objects).details_columns().front().width == 310.0,
        "automatic fitting must stop after the user resizes a column");
    presentation.text_scale = 1.1;
    (*window).set_presentation_settings(presentation);
    (*window).perform_layout();
    require((*objects).details_columns().front().width == 310.0,
        "text scaling must preserve manually owned column widths");
    presentation.text_scale = 1.0;
    (*window).set_presentation_settings(presentation);
    (*window).perform_layout();
    (*window).request_focus(objects);
    const std::filesystem::path previous_location =
        file_manager::ApplicationInteractionProbe::location(*application);
    const bool focused_header = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::f6});
    const bool sorted = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
    require(focused_header && sorted && (*objects).details_sort.read().column.value == "name" &&
                (*objects).details_sort.read().direction == gui_forms::ObjectSortDirection::descending &&
                (*objects).selected_id.read() == document_id &&
                (*objects).details_columns().front().width == 310.0 &&
                file_manager::ApplicationInteractionProbe::location(*application) == previous_location,
            "header Enter must sort and preserve selection/width without opening the selected folder: focus=" +
                std::to_string(focused_header) + " sorted=" + std::to_string(sorted) +
                " column=" + (*objects).details_sort.read().column.value +
                " direction=" + std::to_string(static_cast<int>((*objects).details_sort.read().direction)) +
                " selected=" + std::string((*objects).selected_id.read()) + " expected=" + document_id +
                " width=" + std::to_string((*objects).details_columns().front().width) +
                " location=" + file_manager::path_utf8(file_manager::ApplicationInteractionProbe::location(*application)));
    const bool next_header = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::right});
    const bool sorted_type = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
    require(next_header && sorted_type && (*objects).details_sort.read().column.value == "kind" &&
                (*objects).details_sort.read().direction == gui_forms::ObjectSortDirection::ascending,
            "first type-header request must publish accepted ascending order");
    const std::uintmax_t expected_size = std::filesystem::file_size(fixture.root() / "root.txt");
    for (const gui_forms::ObjectViewItem& item : (*objects).items()) {
        require(item.cells.size() == 4U, "every Details row needs all declared cells");
        if (item.name == "root.txt") {
            require(item.cells[2U].availability == gui_forms::ObjectCellAvailability::available &&
                        item.cells[2U].text == file_manager::format_bytes(expected_size),
                    "regular-file Size must come from its actual observation");
        } else if (item.name == "Documents") {
            require(item.cells[2U].availability == gui_forms::ObjectCellAvailability::not_applicable,
                    "folder inode size must not appear as indexed contents size");
        }
    }
    const std::array<std::string_view, 2> remaining_headers{"size", "modified"};
    for (const std::string_view header : remaining_headers) {
        const bool advanced = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::right});
        const bool ascending = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(advanced && ascending && (*objects).details_sort.read().column.value == header &&
                    (*objects).details_sort.read().direction == gui_forms::ObjectSortDirection::ascending,
                "new factual header must accept ascending order");
        const bool descending = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(descending && (*objects).details_sort.read().column.value == header &&
                    (*objects).details_sort.read().direction == gui_forms::ObjectSortDirection::descending,
                "second factual header activation must accept descending order");
    }
    file_manager::ApplicationInteractionProbe::apply_sort(*application, "name", gui_forms::ObjectSortDirection::ascending);
    const std::string pictures_id = object_id(*objects, "Pictures");
    (*objects).set_selected_ids({document_id, pictures_id}, document_id);
    struct ThrowAfterSelectionCommit final {
        void operator()(const gui_forms::ObjectSelectionChange&) const {
            throw std::runtime_error("fixture postcommit selection failure");
        }
    };
    bool publication_threw{};
    {
        gui_forms::SubscriptionToken failure = (*objects).selection_changed().subscribe(ThrowAfterSelectionCommit{});
        try {
            file_manager::ApplicationInteractionProbe::apply_sort(*application, "name",
                gui_forms::ObjectSortDirection::descending);
        } catch (const std::runtime_error& error) {
            publication_threw = std::string_view(error.what()) == "fixture postcommit selection failure";
        }
    }
    require(publication_threw && (*objects).items().front().name == "Pictures" &&
                (*objects).details_sort.read().column.value == "name" &&
                (*objects).details_sort.read().direction == gui_forms::ObjectSortDirection::descending &&
                file_manager::ApplicationInteractionProbe::sort_is(*application, "name",
                    gui_forms::ObjectSortDirection::descending),
            "postcommit failure must leave actual order, accepted indicator and application intent in agreement");
    (*objects).selected_id = document_id;
    const bool body = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
    const bool opened = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
    require(body && opened, "body Enter must still activate the selected folder");
    struct OpenedFolder final {
        const file_manager::Application& application;
        const std::filesystem::path& root;
        bool operator()() const {
            const bool ready = file_manager::ApplicationInteractionProbe::location(application) == root / "Documents";
            return ready;
        }
    };
    const std::filesystem::path root = fixture.root();
    require_eventually(*application, OpenedFolder{*application, root}, "body activation must navigate");
    require((*objects).details_columns().front().width == 310.0,
            "directory replacement must preserve the session's resized columns");
    const gui_forms::ObjectDetailsSort before_rejection = (*objects).details_sort.read();
    bool rejected{};
    try {
        file_manager::ApplicationInteractionProbe::apply_sort(*application, "invalid-column",
            gui_forms::ObjectSortDirection::descending);
    } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected && file_manager::ApplicationInteractionProbe::sort_is(*application,
                before_rejection.column.value, before_rejection.direction) &&
                (*objects).details_sort.read().column == before_rejection.column &&
                (*objects).details_sort.read().direction == before_rejection.direction,
            "rejected publication must restore application sort intent and old indicator");
}

struct PreparationCancellation final {
    std::size_t& checks;
    std::size_t stop_at{};
    bool operator()() const {
        ++checks;
        const bool stop = checks >= stop_at;
        return stop;
    }
};

void test_search_coverage_survives_paging_and_resets_on_replacement() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false, std::string{});
    ApplicationStopGuard guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    const std::shared_ptr<gui_forms::Label> ready = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.ready"));
    const std::shared_ptr<gui_forms::Label> summary = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.summary"));
    const gui_forms::Control::Ptr more = (*window).find(
        "file-manager-app.shell.workspace.selection.content.heading.more-results");
    require(ready != nullptr, "search must expose its primary status control");
    require(summary != nullptr, "search must expose its coverage status control");
    require(more != nullptr, "search must expose its continuation control");

    fileman::orchestrator::SearchPageInfo partial{};
    partial.source = "catalogue";
    partial.terminal = "partial";
    partial.generation = 17U;
    partial.cursor = fileman::orchestrator::SearchCursorInfo{"catalogue", "next-page"};
    partial.coverage.stale_roots = std::vector<std::string>{"docs"};
    partial.coverage.unavailable_roots = std::vector<std::string>{"removable"};
    partial.coverage.warnings = std::vector<std::string>{"manual reconcile required"};
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, partial, false, false);
    (*window).perform_layout();
    require((*ready).text.read() == "No matches shown · partial search" && (*ready).effectively_visible() &&
                (*ready).absolute_bounds().width > 0.0 && (*more).enabled.read(),
            "empty partial pages must disclose incomplete search and retain continuation");
    require((*summary).text.read().find("index needs refresh") != std::string::npos &&
                (*summary).text.read().find("locations unavailable") != std::string::npos &&
                (*summary).text.read().find("more results available") != std::string::npos,
            "catalogue coverage must survive worker preparation and reach application status");

    fileman::orchestrator::SearchPageInfo final_page{};
    final_page.source = "catalogue";
    final_page.terminal = "success";
    final_page.complete = true;
    final_page.generation = 17U;
    final_page.coverage.stale_roots = std::vector<std::string>{};
    final_page.coverage.unavailable_roots = std::vector<std::string>{};
    final_page.coverage.warnings = std::vector<std::string>{};
    final_page.results = {{"root.txt", fixture.root() / "root.txt", "file", 0U, false}};
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, final_page, true, false);
    require((*ready).text.read() == "1 match shown · index needs refresh" && !(*more).enabled.read() &&
                (*summary).text.read().find("search reported warnings") != std::string::npos &&
                (*summary).text.read().find("locations unavailable") != std::string::npos &&
                (*summary).text.read().find("more results available") == std::string::npos,
            "a completed continuation must not erase earlier coverage gaps or keep a stale more-results claim");

    fileman::orchestrator::SearchPageInfo live{};
    live.source = "live_filesystem";
    live.terminal = "success";
    live.complete = true;
    live.coverage.warnings = std::vector<std::string>{};
    live.coverage.unavailable_paths = std::vector<std::string>{};
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, live, false, false);
    require((*ready).text.read() == "No matches shown" &&
                (*summary).text.read().find("index needs refresh") == std::string::npos &&
                (*summary).text.read().find("locations unavailable") == std::string::npos &&
                (*summary).text.read().find("search reported warnings") == std::string::npos,
            "replacement search must retire coverage from the previous query");

    live.coverage.warnings.reset();
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, live, false, false);
    require((*ready).text.read() == "No matches shown · coverage unavailable",
            "missing coverage must not be silently treated as a fully observed empty result");
    live.terminal = "partial";
    live.complete = false;
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, live, false, false);
    require(!(*more).enabled.read() && (*ready).text.read() == "No matches shown · partial search" &&
                (*summary).text.read().find("search incomplete; no more results available") != std::string::npos,
            "partial pages without a cursor must not promise a continuation");

    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, partial, false, true);
    require((*ready).text.read() == "No criteria matches shown · partial search" &&
                (*summary).text.read().find("indexed matches may have changed") != std::string::npos,
            "criteria must disclose cached-match limits even with zero displayed objects");
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, final_page, true, true);
    require((*ready).text.read() == "1 criteria match shown · index needs refresh",
            "criteria pagination must retain earlier stale-index coverage");
    final_page.results = {{"missing", fixture.root() / "missing.txt", "file", 0U, false}};
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, final_page, false, true);
    require((*ready).text.read() == "No criteria matches shown · some results omitted",
            "unavailable returned paths must not turn into an authoritative no-match claim");
}

void test_search_preparation_owns_observations_and_cancellation() {
    TemporaryTree fixture{};
    const std::uintmax_t fixture_size = std::filesystem::file_size(fixture.root() / "root.txt");
    fileman::orchestrator::SearchPageInfo page{};
    page.source = "live";
    page.complete = true;
    page.results = {
        {"provider-name", fixture.root() / "root.txt", "directory", 999U, false},
        {"folder", fixture.root() / "Documents", "file", 999U, false},
        {"missing", fixture.root() / "missing.txt", "file", 0U, false},
        {"outside", fixture.quarantine(), "directory", 0U, false},
        {"unavailable", fixture.root() / "root.txt", "file", 0U, true},
    };
    // A large but frame-bounded scan token must occupy one shared page allocation,
    // even when several accepted rows retain it.
    const std::string scan_id(64U * 1024U, 's');
    page.coverage.scan_id = scan_id;
    page.results[0].object.root_id = "indexed-root";
    page.results[0].object.file_object_id = "opaque-provider-id";
    page.results[0].object.incarnation = "old-incarnation";
    page.results[0].generation = 19U;
    page.results[0].modified_unix_nanoseconds = -7;
    file_manager::SearchRequestContext submitted{};
    submitted.root_id = "indexed-root";
    submitted.relative_path = "Documents";
    // Ownership-only record: this does not admit a combined text/filter route.
    submitted.text = "original query";
    submitted.exact_filters = {{"name", "original.txt"}, {"kind", "file"}};
    submitted.maximum_results = 250U;
    submitted.incoming_cursor = fileman::orchestrator::SearchCursorInfo{"catalogue", "original-cursor"};
    std::shared_ptr<const file_manager::SearchRequestContext> request =
        std::make_shared<const file_manager::SearchRequestContext>(submitted);
    const std::weak_ptr<const file_manager::SearchRequestContext> request_lifetime = request;
    file_manager::PreparedSearchPage prepared =
        file_manager::prepare_search_page(fixture.root(), page, {}, request);
    request.reset();
    submitted.text = "new control contents";
    submitted.exact_filters.clear();
    submitted.incoming_cursor.reset();
    require(!prepared.cancelled && prepared.rejected == 3U && prepared.entries.size() == 2U,
            "preparation must reject unavailable, absent and outside-root paths");
    require(prepared.page.source == "live" && prepared.page.complete && prepared.page.results.empty(),
            "preparation must retire the redundant raw page records");
    {
        const file_manager::SearchResultSource& source = prepared.entries[0].source;
        require(source.page && (*source.page).lane == "live" && (*source.page).scan_id == scan_id &&
                    source.page == prepared.entries[1].source.page &&
                    source.record.name == "provider-name" && source.record.kind == "directory" &&
                    source.record.size == 999 && source.record.object.file_object_id == "opaque-provider-id" &&
                    source.record.object.incarnation == "old-incarnation" && source.record.generation == 19U &&
                    source.record.modified_unix_nanoseconds == -7,
                "preparation must preserve different provider facts separately from the current observation");
        require((*source.page).request &&
                    (*source.page).request == (*prepared.entries[1].source.page).request,
                "rows must share one immutable submitted request");
        const file_manager::SearchRequestContext& actual_request = *(*source.page).request;
        require(actual_request.root_id == "indexed-root" && actual_request.relative_path == "Documents" &&
                    actual_request.text == "original query" && actual_request.descendants &&
                    actual_request.maximum_results == 250U && actual_request.exact_filters.size() == 2U &&
                    actual_request.exact_filters[0].value == "original.txt" && actual_request.incoming_cursor &&
                    (*actual_request.incoming_cursor).value == "original-cursor",
                "request arguments must survive retirement and later query/filter mutations");
    }
    require(prepared.entries[0].entry.name == "root.txt" && !prepared.entries[0].entry.directory &&
                prepared.entries[0].entry.metadata.logical_size == fixture_size &&
                prepared.entries[0].entry.identity.available() && prepared.entries[1].entry.directory,
            "prepared rows must use native facts rather than provider display metadata");
    std::size_t checks{};
    const file_manager::PreparedSearchPage cancelled = file_manager::prepare_search_page(
        fixture.root(), page, PreparationCancellation{checks, 5U});
    require(cancelled.cancelled && cancelled.entries.empty() && cancelled.rejected == 0U && checks == 5U,
            "cancellation between records must discard the partial prepared page");
    checks = 0U;
    const file_manager::PreparedSearchPage precancelled = file_manager::prepare_search_page(
        fixture.root(), page, PreparationCancellation{checks, 1U});
    require(precancelled.cancelled && precancelled.entries.empty() && checks == 1U,
            "pre-cancelled preparation must return before inspecting records");
    fileman::orchestrator::SearchPageInfo oversized{};
    oversized.results.resize(501U);
    bool refused{};
    try {
        const file_manager::PreparedSearchPage invalid =
            file_manager::prepare_search_page(fixture.root(), std::move(oversized));
        (void)invalid;
    } catch (const std::length_error&) { refused = true; }
    require(refused, "oversized provider pages must fail before observation/allocation of entries");
    const bool linked = create_fixture_link(fixture.root() / "Documents", fixture.root() / "alias", true);
    if (linked) {
        fileman::orchestrator::SearchPageInfo linked_page{};
        linked_page.results = {{"inside", fixture.root() / "alias/inside.txt", "file", 0U, false}};
        const file_manager::PreparedSearchPage linked_result =
            file_manager::prepare_search_page(fixture.root(), std::move(linked_page));
        require(linked_result.entries.empty() && linked_result.rejected == 1U,
                "preparation must preserve the refusal to traverse a symlink parent");
    }
    const bool removed = std::filesystem::remove(fixture.root() / "root.txt");
    require(removed && prepared.entries[0].entry.name == "root.txt" &&
                prepared.entries[0].entry.metadata.logical_size == fixture_size,
            "prepared values must own their observation without retaining source-file handles");
    const std::weak_ptr<const file_manager::SearchPageSource> page_lifetime = prepared.entries[0].source.page;
    prepared.entries.pop_back();
    require(!page_lifetime.expired(), "one remaining row must keep shared page provenance alive");
    prepared.entries.clear();
    require(page_lifetime.expired() && request_lifetime.expired(),
            "retiring the last row must release shared page provenance and request context");
}

void test_search_match_claims_remain_bounded() {
    file_manager::SearchResultSource source{};
    file_manager::SearchMatchPresentation presentation = file_manager::describe_search_match(source);
    require(presentation.source_badge == "UNREPORTED" && presentation.match_summary == "Match reason not reported",
            "absent provenance must not become a live observation or match claim");
    file_manager::SearchPageSource page{.lane = "future-source", .generation = 99U};
    source.page = std::make_shared<const file_manager::SearchPageSource>(std::move(page));
    fileman::orchestrator::SearchEvidenceInfo first{};
    first.kind = "exact_name";
    first.channel = "future-channel";
    first.inferred = true;
    fileman::orchestrator::SearchEvidenceInfo later{};
    later.kind = "exact_path";
    later.channel = "exact";
    later.exact = true;
    source.record.evidence = std::vector<fileman::orchestrator::SearchEvidenceInfo>{first, later};
    presentation = file_manager::describe_search_match(source);
    require(presentation.source_badge == "OTHER" && presentation.source_label == "Unrecognized source" &&
                presentation.match_summary == "Other match evidence reported · inferred",
            "unknown channels must remain uninterpreted and later evidence must not replace the first claim");
    file_manager::SearchPageSource live{.lane = "live_filesystem"};
    source.page = std::make_shared<const file_manager::SearchPageSource>(std::move(live));
    first.channel = "live_filesystem";
    first.inferred = false;
    source.record.evidence = std::vector<fileman::orchestrator::SearchEvidenceInfo>{first};
    presentation = file_manager::describe_search_match(source);
    require(presentation.source_badge == "LIVE" &&
                presentation.match_summary == "Provider reports a live name/path match",
            "live path matching must not be promoted to indexed or current-file predicate verification");
}

void test_search_source_records_follow_displayed_rows() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false, std::string{});
    ApplicationStopGuard guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    fileman::orchestrator::SearchPageInfo page{};
    page.source = "catalogue";
    page.terminal = "success";
    page.complete = true;
    page.generation = 27U;
    page.results = {{"stored-root", fixture.root() / "root.txt", "file", -1, false}};
    page.results[0].object.file_object_id = "original-record";
    page.results[0].generation = 26U;
    page.results[0].rank = 8U;
    page.results[0].certainty = 0.75;
    fileman::orchestrator::SearchEvidenceInfo evidence{};
    evidence.kind = "exact_name";
    evidence.channel = "exact";
    evidence.score = 1.0;
    evidence.exact = true;
    page.results[0].evidence = std::vector<fileman::orchestrator::SearchEvidenceInfo>{evidence};
    file_manager::SearchRequestContext request_values{};
    request_values.root_id = "fixture-root";
    request_values.text = "coverage";
    request_values.maximum_results = 100U;
    const std::shared_ptr<const file_manager::SearchRequestContext> first_request =
        std::make_shared<const file_manager::SearchRequestContext>(request_values);
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, page, false, false, first_request);
    file_manager::SearchResultSource retained =
        file_manager::ApplicationInteractionProbe::source_for_path(*application, fixture.root() / "root.txt");
    require(retained.page && (*retained.page).lane == "catalogue" && (*retained.page).generation == 27U &&
                retained.record.generation == 26U && retained.record.size == -1 &&
                retained.record.object.file_object_id == "original-record" && !(*retained.page).scan_id &&
                retained.record.rank == 8U && retained.record.certainty == 0.75 && retained.record.evidence &&
                (*retained.record.evidence)[0].kind == "exact_name" && (*retained.page).request == first_request,
            "UI search publication must own the original provider record without page-generation substitution");

    page.results[0].object.file_object_id = "duplicate-new-record";
    page.generation = 28U;
    page.results.push_back({"stored-folder", fixture.root() / "Documents", "directory", 0, false});
    page.results[1].object.file_object_id = "folder-record";
    request_values.incoming_cursor = fileman::orchestrator::SearchCursorInfo{"catalogue", "next-page"};
    const std::shared_ptr<const file_manager::SearchRequestContext> second_request =
        std::make_shared<const file_manager::SearchRequestContext>(request_values);
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, page, true, false, second_request);
    retained = file_manager::ApplicationInteractionProbe::source_for_path(*application, fixture.root() / "root.txt");
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 2U &&
                retained.record.object.file_object_id == "original-record" && (*retained.page).request == first_request,
            "append must retain original duplicate pairs and add only new displayed rows");
    const file_manager::SearchResultSource folder_source =
        file_manager::ApplicationInteractionProbe::source_for_path(*application, fixture.root() / "Documents");
    require((*folder_source.page).request == second_request,
            "new appended rows must retain their own submitted continuation context");
    const gui_forms::CorrespondenceItem original_card =
        file_manager::ApplicationInteractionProbe::correspondence_for_path(*application, fixture.root() / "root.txt");
    const gui_forms::CorrespondenceItem later_card =
        file_manager::ApplicationInteractionProbe::correspondence_for_path(*application, fixture.root() / "Documents");
    require(original_card.information_detail == "Index generation 27 · record generation 26" &&
                original_card.excerpt == "Provider reports a name match" &&
                later_card.information_detail == "Index generation 28" &&
                later_card.excerpt == "Match reason not reported",
            "appended cards must retain each row's original generation and report missing match reasons honestly");

    file_manager::ApplicationInteractionProbe::deliver_obsolete_search(*application, {});
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 2U,
            "obsolete search completion must not retire current source records");
    file_manager::ApplicationInteractionProbe::deliver_cancelled_search(*application, false);
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 2U,
            "cancelled search completion must not retire current source records");
    page.source = "live_filesystem";
    page.coverage.scan_id = "replacement-scan";
    page.results.erase(page.results.begin());
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, page, false, false);
    retained = file_manager::ApplicationInteractionProbe::source_for_path(*application, fixture.root() / "Documents");
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 1U &&
                retained.page && (*retained.page).lane == "live_filesystem" &&
                (*retained.page).scan_id == "replacement-scan",
            "replacement must retire old records and retain the actual source lane/scan");

    page.source = "catalogue";
    page.coverage.scan_id.reset();
    request_values.text.clear();
    request_values.incoming_cursor.reset();
    request_values.exact_filters = {{"kind", "directory"}};
    const std::shared_ptr<const file_manager::SearchRequestContext> criteria_request =
        std::make_shared<const file_manager::SearchRequestContext>(request_values);
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, page, false, true, criteria_request);
    retained = file_manager::ApplicationInteractionProbe::source_for_path(*application, fixture.root() / "Documents");
    require(retained.page && (*retained.page).lane == "catalogue" && !(*retained.page).scan_id &&
                retained.record.object.file_object_id == "folder-record" && (*retained.page).request == criteria_request &&
                (*(*retained.page).request).exact_filters[0].value == "directory",
            "criteria publication must preserve its paired source record too");
    page.results[0].object.file_object_id = "duplicate-folder";
    page.results.push_back({"root", fixture.root() / "root.txt", "file", 0, false});
    file_manager::ApplicationInteractionProbe::show_coverage_page(*application, page, true, true);
    retained = file_manager::ApplicationInteractionProbe::source_for_path(*application, fixture.root() / "Documents");
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 2U &&
                retained.record.object.file_object_id == "folder-record",
            "criteria append must retain the original source when skipping a duplicate");
    file_manager::ApplicationInteractionProbe::deliver_cancelled_search(*application, true);
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 2U,
            "cancelled criteria delivery must leave displayed source records intact");
    file_manager::ApplicationInteractionProbe::publish_root_directory(*application);
    require(file_manager::ApplicationInteractionProbe::source_count(*application) == 0U,
            "ordinary directory publication must release search source records");
}

void test_search_supersession_retires_replies_and_shutdown() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false, "");
    ApplicationStopGuard guard{*application};
    const std::uint64_t old_generation =
        file_manager::ApplicationInteractionProbe::search_generation(*application);
    require(!file_manager::ApplicationInteractionProbe::search_cancelled(application, old_generation),
            "the current query must remain eligible before supersession");
    file_manager::ApplicationInteractionProbe::advance_search_generation(*application);
    require(file_manager::ApplicationInteractionProbe::search_cancelled(application, old_generation),
            "a superseded query must become ineligible");
    file_manager::ApplicationInteractionProbe::run_search_job(application, old_generation, false);
    file_manager::ApplicationInteractionProbe::run_search_job(application, old_generation, true);
    require(file_manager::ApplicationInteractionProbe::pending_ui_count(*application) == 0U,
            "obsolete search and criteria jobs must not enqueue success or failure replies");
    const std::uint64_t current_generation =
        file_manager::ApplicationInteractionProbe::search_generation(*application);
    require(!file_manager::ApplicationInteractionProbe::search_cancelled(application, current_generation),
            "supersession must leave the replacement query eligible");
    (*application).stop();
    require(file_manager::ApplicationInteractionProbe::search_cancelled(application, current_generation),
            "shutdown must retire even the current query");
    file_manager::ApplicationInteractionProbe::run_search_job(application, current_generation, false);
    file_manager::ApplicationInteractionProbe::run_search_job(application, current_generation, true);
}

void test_selected_file_previews_reach_visible_layout() {
    TemporaryTree fixture{};
    std::ofstream literal_text(fixture.root() / "root.txt", std::ios::binary | std::ios::trunc);
    literal_text << "root\nA&B && C&D\n";
    literal_text << "café αβ 日本語\n";
    literal_text << std::string(file_manager::maximum_text_preview_bytes, 'x');
    literal_text.close();
    require(literal_text.good(), "literal preview fixture must be written completely");
    const std::filesystem::path source = std::filesystem::path(__FILE__).parent_path().parent_path() /
        "ui/boards/file_manager/assets/house/view@2x.png";
    const bool copied = std::filesystem::copy_file(source, fixture.root() / "preview.png");
    require(copied, "preview fixture must contain a real decodable PNG");
    const bool unsupported_copied = std::filesystem::copy_file(source, fixture.root() / "unsupported.bin");
    require(unsupported_copied, "unsupported fixture must exist before enumeration");
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false, std::string{});
    ApplicationStopGuard stop_guard(*application);
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>((*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::Label> text =
        std::dynamic_pointer_cast<gui_forms::Label>((*window).find("fm.inspector.preview.text"));
    const std::shared_ptr<gui_forms::PictureBox> picture =
        std::dynamic_pointer_cast<gui_forms::PictureBox>((*window).find("fm.inspector.preview.image"));
    require(objects && text && picture, "assembled application must own preview controls");
    require_eventually(*application, ObjectNamed{*objects, "preview.png"}, "preview fixture must enumerate");
    const std::string text_id = object_id(*objects, "root.txt");
    const bool text_selected = (*window).perform_semantic_action(text_id, gui_forms::SemanticAction::select);
    require(text_selected, "text must be selected through the public user action");
    require_eventually(*application, TextPreviewReady{*text}, "selected text must reach the preview control");
    (*window).perform_layout();
    const gui_forms::Control::Ptr preview_surface = (*window).find(
        "file-manager-app.shell.workspace.selection.inspector.facts.preview.surface");
    require(preview_surface != nullptr, "selected preview surface must exist");
    require_preview_uses_surface(*text, *preview_surface);
    const gui_forms::Rect text_bounds = (*text).committed_arranged_bounds();
    require((*text).effectively_visible() && text_bounds.width >= 100.0 && text_bounds.height >= 60.0,
        "selected text must have a visible readable layout, not merely loaded bytes");
    ImageRecordingPainter text_painter{};
    (*text).on_paint(text_painter, {0.0, 0.0, text_bounds.width, text_bounds.height});
    require(text_painter.text_runs > 0U && text_painter.text_color.red >= 200U &&
        text_painter.text_color.green >= 200U && text_painter.text_color.blue >= 200U,
        "preview must paint readable light text against its authored dark surface");
    require(text_painter.literal_ampersands,
        "file text must retain literal ampersands rather than interpret keyboard mnemonics");
    const std::shared_ptr<gui_forms::Label> coverage = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.workspace.selection.inspector.facts.preview.kind"));
    require(coverage && (*coverage).text.read() == "Text excerpt · 64 KiB limit" &&
                (*coverage).effectively_visible() &&
                (*coverage).absolute_bounds().y >= (*text).absolute_bounds().bottom(),
        "byte-limit disclosure must remain visible outside the elided preview body");
    require((*text).text.read().find("preview limited") == std::string::npos,
        "preview body must not mix synthetic truncation messages with file contents");
    require((*text).resolved_font().role == gui_forms::FontRole::monospace,
        "the selected text excerpt must use the declared monospace font role");
    const std::size_t ordinary_lines = (*text).maximum_lines.read();
    require(ordinary_lines > 1U && ordinary_lines <= 32U, "visible text must have a finite viewport line budget");
    const gui_forms::PresentationSettings original_presentation = (*window).presentation_settings();
    gui_forms::PresentationSettings larger_text = original_presentation;
    larger_text.text_scale = 2.0;
    (*window).set_presentation_settings(larger_text);
    (*window).perform_layout();
    require_preview_uses_surface(*text, *preview_surface);
    require((*text).maximum_lines.read() >= 1U && (*text).maximum_lines.read() < ordinary_lines &&
        (*text).resolved_font().size == 13.0 && (*text).effective_text_scale() == 2.0,
        "larger text must reduce the bounded row budget without shrinking the authored font");
    ImageRecordingPainter scaled_text_painter{};
    const gui_forms::Rect scaled_text_bounds = (*text).committed_arranged_bounds();
    (*text).on_paint(scaled_text_painter, {0.0, 0.0, scaled_text_bounds.width, scaled_text_bounds.height});
    require(scaled_text_painter.text_runs > 0U && scaled_text_painter.text_runs <= (*text).maximum_lines.read(),
        "scaled long UTF-8 content must retain bounded paint work");
    (*window).set_presentation_settings(original_presentation);
    (*window).perform_layout();
    require((*text).maximum_lines.read() == ordinary_lines, "restoring text scale must restore the row budget");

    const std::shared_ptr<gui_forms::SplitContainer> inspector_split =
        std::dynamic_pointer_cast<gui_forms::SplitContainer>((*window).find("file-manager-app.shell.workspace.selection"));
    require(inspector_split != nullptr, "preview must belong to the resizable inspector");
    const double original_distance = (*inspector_split).splitter_distance.read();
    (*inspector_split).splitter_distance = original_distance - 100.0;
    (*window).perform_layout();
    require_preview_uses_surface(*text, *preview_surface);
    require((*text).committed_arranged_bounds().width > text_bounds.width + 50.0 &&
        (*objects).selected_id.read() == text_id,
        "widening the inspector must widen the text body without changing selection");
    (*inspector_split).splitter_distance = original_distance;
    (*window).perform_layout();
    const std::filesystem::path refreshed_path = fixture.root() / "root.txt";
    const file_manager::ObjectIdentity before_refresh = file_manager::observe_identity(refreshed_path);
    constexpr std::string_view refreshed_text = "root changed in place\nA&B && C&D\n";
    std::ofstream replacement(refreshed_path, std::ios::binary | std::ios::trunc);
    replacement << refreshed_text;
    replacement.close();
    require(replacement.good() && file_manager::observe_identity(refreshed_path) == before_refresh,
        "refresh fixture must change contents without changing filesystem identity");
    const bool refresh_focused = (*window).request_focus(objects);
    const bool refresh_requested = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::f5});
    require(refresh_focused && refresh_requested, "ordinary F5 must refresh the selected file");
    struct RefreshedTextReady final {
        const gui_forms::Label& text;
        const gui_forms::Label& coverage;
        std::string_view expected{};
        bool operator()() const {
            const bool ready = text.visible.read() && text.text.read() == expected &&
                coverage.text.read() == "Text excerpt · UTF-8";
            return ready;
        }
    };
    require_eventually(*application, RefreshedTextReady{*text, *coverage, refreshed_text},
        "same-identity refresh must replace preview bytes and retire the old truncation notice");
    require((*objects).selected_id.read() == text_id,
        "refresh must preserve selection while replacing its preview revision");
    // Prime retained chunks while text is selected, as the native host does.
    // A first paint only after PNG completion would miss stale replay state.
    ImageRecordingPainter text_window_painter{};
    static_cast<void>((*window).paint(text_window_painter));
    const std::string image_id = object_id(*objects, "preview.png");
    const bool image_selected = (*window).perform_semantic_action(image_id, gui_forms::SemanticAction::select);
    require(image_selected, "image must be selected through the public user action");
    require_eventually(*application, ImagePreviewReady{*picture}, "selected PNG must enter the application image registry");
    require((*coverage).text.read() == "Image · bounded PNG preview",
        "changing selection must retire the previous text coverage notice");
    (*window).perform_layout();
    const gui_forms::Rect image_bounds = (*picture).image_bounds();
    require_preview_uses_surface(*picture, *preview_surface);
    const gui_forms::Rect picture_absolute = (*picture).absolute_bounds();
    const gui_forms::Rect surface_absolute = (*preview_surface).absolute_bounds();
    require(surface_absolute.contains(picture_absolute),
        "selected image control must remain inside its preview clip");
    require((*picture).effectively_visible() && image_bounds.width > 0.0 && image_bounds.height > 0.0,
        "selected PNG must have visible image geometry");
    const gui_forms::Size image_size = (*picture).image_size();
    const double source_ratio = image_size.width / image_size.height;
    const double displayed_ratio = image_bounds.width / image_bounds.height;
    require(std::abs(displayed_ratio - source_ratio) < 0.000001,
        "filling the preview control must preserve the source image aspect ratio");
    ImageRecordingPainter painter{};
    const gui_forms::Rect picture_bounds = (*picture).committed_arranged_bounds();
    (*picture).on_paint(painter, {0.0, 0.0, picture_bounds.width, picture_bounds.height});
    require(painter.images == 1U, "selected PNG must issue an image draw");
    ImageRecordingPainter whole_window_painter{};
    whole_window_painter.tracked_image = (*picture).image.read();
    whole_window_painter.tracked_surface_color = gui_forms::Color::rgba(29, 42, 55);
    whole_window_painter.tracked_surface_size = {surface_absolute.width, surface_absolute.height};
    static_cast<void>((*window).paint(whole_window_painter));
    require(whole_window_painter.tracked_image_draws > 0U,
        "whole-window retained replay must include the selected image, not only direct control painting");
    require(whole_window_painter.tracked_surface_fill_order > 0U &&
        whole_window_painter.tracked_image_order > whole_window_painter.tracked_surface_fill_order,
        "selected image must paint after its opaque preview surface rather than underneath it");

    // Exercise non-square source geometry through the same retained consumer.
    // These raw-pixel fixtures test layout only, not additional preview formats.
    struct ImageShape final {
        std::uint32_t width{};
        std::uint32_t height{};
    };
    const std::array<ImageShape, 2U> shapes{{{2U, 4U}, {4U, 2U}}};
    std::array<std::byte, 32U> pixels{};
    pixels.fill(std::byte{255U});
    const gui_forms::ImageId selected_image = (*picture).image.read();
    for (const ImageShape shape : shapes) {
        const std::uint64_t row_bytes = static_cast<std::uint64_t>(shape.width) * 4U;
        const gui_forms::ImageLoadResult loaded = (*window).load_bgra32_premultiplied(
            shape.width, shape.height, row_bytes, pixels);
        require(static_cast<bool>(loaded), "aspect fixture must register its eight opaque pixels");
        (*picture).image = loaded.image;
        const gui_forms::Rect drawn = (*picture).image_bounds();
        const double expected_ratio = static_cast<double>(shape.width) / static_cast<double>(shape.height);
        const double actual_ratio = drawn.width / drawn.height;
        require(drawn.width > 0.0 && drawn.height > 0.0 &&
            std::abs(actual_ratio - expected_ratio) < 0.000001 &&
            (std::abs(drawn.width - picture_bounds.width) < 0.000001 ||
             std::abs(drawn.height - picture_bounds.height) < 0.000001),
            "portrait and landscape images must fill one content axis without distortion");
        (*picture).image = selected_image;
        const bool removed = (*window).remove_image(loaded.image);
        require(removed, "temporary aspect fixture must release its registry ownership");
    }

    // The first Mac native probe was constrained to 1024x674 by its desktop.
    // That ordinary viewport has room for content and a usable inspector.
    (*window).resize({1024.0, 674.0});
    (*window).perform_layout();
    require_preview_uses_surface(*picture, *preview_surface);
    require((*picture).effectively_visible() && (*picture).image_bounds().width >= 100.0,
        "ordinary 1024-wide browsing must keep the selected preview available by default");
    (*window).resize({800.0, 674.0});
    (*window).perform_layout();
    require_preview_uses_surface(*picture, *preview_surface);
    require((*picture).effectively_visible(),
        "narrowing should retire the folder tree before the selected-file inspector");

    constexpr std::string_view toggle_id = "file-manager-app.shell.workspace.selection.inspector.facts.preview.toggle";
    const std::shared_ptr<gui_forms::Button> toggle = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find(toggle_id));
    const std::shared_ptr<gui_forms::PropertyList> properties = std::dynamic_pointer_cast<gui_forms::PropertyList>(
        (*window).find("fm.selection.properties"));
    require(toggle && properties, "preview must expose an ordinary expansion control in the single scroll owner");
    const double expanded_height = (*properties).header_height.read();
    (*window).resize({1340.0, 500.0});
    (*window).perform_layout();
    const double compact_height = (*properties).header_height.read();
    require(!(*picture).effectively_visible() && compact_height < expanded_height && (*toggle).enabled.read(),
        "short-window collapse must release header space and leave expansion available");
    require((*toggle).effectively_visible(), "short-window preview expansion control must remain visible");
    const gui_forms::Rect toggle_bounds = (*toggle).committed_arranged_bounds();
    require(toggle_bounds.width > 0.0 && toggle_bounds.height > 0.0,
        "preview expansion control must have a nonempty target");
    const bool expanded = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(expanded, "short-window preview expansion must accept a user action");
    (*window).perform_layout();
    require((*picture).effectively_visible() && (*properties).header_height.read() == expanded_height &&
        (*objects).selected_id.read() == image_id,
        "manual expansion must restore the existing preview without changing selection");
    const bool collapsed = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(collapsed, "preview collapse must accept a user action");
    (*window).resize({1340.0, 850.0});
    (*window).perform_layout();
    require(!(*picture).effectively_visible() && (*properties).header_height.read() == compact_height,
        "an explicit collapsed preference must survive later resize");
    const std::string unsupported_id = object_id(*objects, "unsupported.bin");
    const bool unsupported_selected = (*window).perform_semantic_action(unsupported_id, gui_forms::SemanticAction::select);
    require(unsupported_selected, "unsupported file must accept ordinary selection");
    const bool explanation_expanded = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(explanation_expanded, "unavailable preview explanation must be expandable");
    require_eventually(*application, UnavailablePreviewReady{*text}, "unsupported format must explain its limitation after expansion");
    (*window).perform_layout();
    require((*text).effectively_visible() && !(*picture).visible.read(),
        "an unavailable preview must display its explanation without retaining the previous file image");
    require_preview_uses_surface(*text, *preview_surface);
    std::cout << "preview layout: text=" << text_bounds.width << 'x' << text_bounds.height
              << " lines=" << ordinary_lines << " image=" << picture_bounds.width << 'x'
              << picture_bounds.height << " scale-and-pane-resize=passed\n";
}

void test_application_command_surfaces_and_house_mark() {
    TemporaryTree tree_fixture{};
    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(tree_fixture.root(), std::nullopt, false,
                                                    std::string{});
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*window).perform_layout();

    const std::shared_ptr<gui_forms::PropertyList> properties =
        std::dynamic_pointer_cast<gui_forms::PropertyList>(
            (*window).find("fm.selection.properties"));
    const gui_forms::Control::Ptr preview =
        (*window).find("file-manager-app.shell.workspace.selection.inspector.facts.preview");
    require(properties && preview && (*properties).header_content() == preview &&
                (*preview).parent() == properties,
            "preview and properties must share the PropertyList scroll owner");
    const gui_forms::Control::Ptr tree_seam =
        (*window).find("file-manager-app.shell.workspace.splitter");
    const gui_forms::Control::Ptr selection_seam =
        (*window).find("file-manager-app.shell.workspace.selection.splitter");
    require(tree_seam && selection_seam && (*tree_seam).committed_arranged_bounds().width == 12.0 &&
                (*selection_seam).committed_arranged_bounds().width == 12.0 &&
                (*tree_seam).visual_outsets().left == 9.0 &&
                (*tree_seam).visual_outsets().right == 9.0 &&
                (*selection_seam).visual_outsets().left == 9.0 &&
                (*selection_seam).visual_outsets().right == 9.0,
            "real tree and selection seams must keep 3/12 geometry plus complete engaged shadow "
            "outsets");

    const gui_forms::Control::Ptr mark = (*window).find("file-manager-app.shell.title.mark");
    const gui_forms::Control::Ptr mark_front =
        (*window).find("file-manager-app.shell.title.mark.front");
    require(mark && (*mark).committed_arranged_bounds().width == 30.0 &&
                (*mark).committed_arranged_bounds().height == 30.0 && mark_front &&
                (*mark_front).committed_arranged_bounds().width == 27.0 &&
                (*mark_front).committed_arranged_bounds().height == 25.0 &&
                (*mark_front).authored_surface_material().has_value() &&
                (*(*mark_front).authored_surface_material()).fills.size() >= 2U,
            "generated Web.Forms application mark must retain its fixed title slot and layered "
            "face without post-generation replacement");

    std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    require(objects != nullptr, "application object field must exist");
    const std::shared_ptr<gui_forms::TreeView> tree =
        std::dynamic_pointer_cast<gui_forms::TreeView>((*window).find("fm.navigation.tree"));
    require((*objects).icon_cell_size.read() == gui_forms::Size{104.0, 86.0} &&
                (*objects).image_list.read() &&
                (*(*objects).image_list.read()).image_size() == gui_forms::Size{42.0, 42.0} && tree &&
                (*tree).image_list.read() &&
                (*(*tree).image_list.read()).image_size() == gui_forms::Size{17.0, 17.0},
            "File Manager must supply the exact compact object and tree art geometry");
    const gui_forms::Control::Ptr selection_group =
        (*window).find("file-manager-app.shell.commands.selection-group");
    const gui_forms::Control::Ptr arrange_group =
        (*window).find("file-manager-app.shell.commands.arrange-group");
    const gui_forms::Control::Ptr command_shelf = (*window).find("file-manager-app.shell.commands");
    const gui_forms::Control::Ptr selection_actions =
        (*window).find("file-manager-app.shell.commands.selection-group.actions");
    const gui_forms::Control::Ptr arrange_actions =
        (*window).find("file-manager-app.shell.commands.arrange-group.actions");
    const std::shared_ptr<gui_forms::Label> selection_caption =
        std::dynamic_pointer_cast<gui_forms::Label>(
            (*window).find("file-manager-app.shell.commands.selection-group.label"));
    const std::shared_ptr<gui_forms::Label> arrange_caption =
        std::dynamic_pointer_cast<gui_forms::Label>(
            (*window).find("file-manager-app.shell.commands.arrange-group.label"));
    const std::shared_ptr<gui_forms::DropDownButton> more =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.overflow"));
    const std::shared_ptr<gui_forms::DropDownButton> view_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.arrange-group.actions.details"));
    const std::shared_ptr<gui_forms::DropDownButton> sort_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.arrange-group.actions.refresh"));
    const std::shared_ptr<gui_forms::DropDownButton> move_copy_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.selection-group.actions.copy"));
    const std::shared_ptr<gui_forms::Button> delete_button =
        std::dynamic_pointer_cast<gui_forms::Button>(
            (*window).find("file-manager-app.shell.commands.selection-group.actions.delete"));
    const std::shared_ptr<gui_forms::Button> properties_button =
        std::dynamic_pointer_cast<gui_forms::Button>(
            (*window).find("file-manager-app.shell.commands.arrange-group.actions.settings"));
    require(command_shelf && selection_actions && arrange_actions && selection_group &&
                arrange_group && (*selection_group).visible.read() && (*arrange_group).visible.read() &&
                selection_caption && (*selection_caption).text.read() == "SELECTION" &&
                arrange_caption && (*arrange_caption).text.read() == "ARRANGE & INSPECT" && more &&
                (*more).visible.read() && (*more).layout_collapsed() && !(*more).effectively_visible() &&
                view_button && sort_button && move_copy_button && delete_button &&
                properties_button,
            "ordinary shelf must retain two labelled groups and three real drop-down commands");
    for (const std::shared_ptr<gui_forms::Button>& button :
         {std::static_pointer_cast<gui_forms::Button>(move_copy_button), delete_button,
          std::static_pointer_cast<gui_forms::Button>(view_button),
          std::static_pointer_cast<gui_forms::Button>(sort_button), properties_button}) {
        const std::optional<gui_forms::ControlStateRecipes>& recipes =
            (*button).visual_recipes_override();
        const std::shared_ptr<gui_forms::ImageList> image_list = (*button).image_list();
        require(recipes.has_value(),
                "every permanent shelf member must retain authored visual recipes");
        const gui_forms::ControlVisualRecipe& normal =
            (*recipes).resolve(gui_forms::ControlSurfaceState::normal);
        require(image_list && (*image_list).image_size() == gui_forms::Size{28.0, 28.0} &&
                    normal.material.fills.size() == 1U &&
                    normal.material.fills.front().kind == gui_forms::MaterialFillKind::solid &&
                    normal.material.fills.front().color.alpha == 0U && normal.material.border.present() &&
                    (*normal.material.border.value()).color.alpha == 0U &&
                    (*recipes).resolve(gui_forms::ControlSurfaceState::normal) !=
                        (*recipes).resolve(gui_forms::ControlSurfaceState::hot) &&
                    (*recipes).resolve(gui_forms::ControlSurfaceState::hot) !=
                        (*recipes).resolve(gui_forms::ControlSurfaceState::pressed) &&
                    (*recipes).resolve(gui_forms::ControlSurfaceState::normal) !=
                        (*recipes).resolve(gui_forms::ControlSurfaceState::disabled),
                "ordinary shelf commands must use 28-unit art on a transparent rest plate with "
                "distinct active states");
    }
    const gui_forms::Rect shelf_bounds = (*command_shelf).committed_arranged_bounds();
    const gui_forms::Rect selection_bounds = (*selection_group).committed_arranged_bounds();
    const gui_forms::Rect arrange_bounds = (*arrange_group).committed_arranged_bounds();
    const gui_forms::Rect selection_actions_bounds =
        (*selection_actions).committed_arranged_bounds();
    const gui_forms::Rect arrange_actions_bounds = (*arrange_actions).committed_arranged_bounds();
    const gui_forms::Rect move_copy_bounds = (*move_copy_button).committed_arranged_bounds();
    const gui_forms::Rect delete_bounds = (*delete_button).committed_arranged_bounds();
    const gui_forms::Rect view_bounds = (*view_button).committed_arranged_bounds();
    const gui_forms::Rect sort_bounds = (*sort_button).committed_arranged_bounds();
    const gui_forms::Rect selection_caption_bounds =
        (*selection_caption).committed_arranged_bounds();
    const gui_forms::Rect arrange_caption_bounds = (*arrange_caption).committed_arranged_bounds();
    const bool office_pearl_geometry =
        shelf_bounds.height == 72.0 && selection_bounds.width >= 176.0 &&
        selection_bounds.height == 69.0 && arrange_bounds.width >= 306.0 &&
        arrange_bounds.height == 69.0 && selection_actions_bounds.height == 48.0 &&
        arrange_actions_bounds.height == 48.0 && move_copy_bounds.height == 48.0 &&
        delete_bounds.height == 48.0 && view_bounds.height == 48.0 && sort_bounds.height == 48.0 &&
        selection_caption_bounds.height == 16.0 && arrange_caption_bounds.height == 16.0 &&
        selection_caption_bounds.y >=
            selection_actions_bounds.y + selection_actions_bounds.height &&
        arrange_caption_bounds.y >= arrange_actions_bounds.y + arrange_actions_bounds.height &&
        arrange_bounds.x >= selection_bounds.x + selection_bounds.width + 4.0;
    if (!office_pearl_geometry) {
        throw std::runtime_error(
            "ordinary Office Pearl geometry mismatch: shelf=" + rect_text(shelf_bounds) +
            " selection=" + rect_text(selection_bounds) + " arrange=" + rect_text(arrange_bounds) +
            " selection-actions=" + rect_text(selection_actions_bounds) +
            " arrange-actions=" + rect_text(arrange_actions_bounds) +
            " move-copy=" + rect_text(move_copy_bounds) + " delete=" + rect_text(delete_bounds) +
            " view=" + rect_text(view_bounds) + " sort=" + rect_text(sort_bounds) +
            " selection-caption=" + rect_text(selection_caption_bounds) +
            " arrange-caption=" + rect_text(arrange_caption_bounds));
    }
    std::shared_ptr<gui_forms::MenuStrip> application_menu =
        std::dynamic_pointer_cast<gui_forms::MenuStrip>((*window).find("fm.application.menu"));
    require(application_menu && (*application_menu).selected_item_id.read() == "fm.menu.home",
            "Home command category must remain selected above the permanent shelf");
    std::vector<gui_forms::SemanticNode> menu_semantics =
        (*application_menu).semantic_virtual_children();
    const gui_forms::SemanticNode* home_category =
        find_menu_category(menu_semantics, "fm.menu.home");
    require(home_category != nullptr &&
                gui_forms::has_semantic_state((*home_category).states,
                                              gui_forms::SemanticState::selected) &&
                !gui_forms::has_semantic_state((*home_category).states,
                                               gui_forms::SemanticState::expanded),
            "closed application menu must publish Home as selected but not expanded");
    {
        const std::string diagnostic =
            "File popup must open without changing the selected Home category";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.file", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    menu_semantics = (*application_menu).semantic_virtual_children();
    const gui_forms::SemanticNode* open_file_category =
        find_menu_category(menu_semantics, "fm.menu.file");
    const gui_forms::SemanticNode* selected_home_category =
        find_menu_category(menu_semantics, "fm.menu.home");
    {
        const std::string diagnostic =
            "transient File expansion must remain distinct from persistent Home category selection";
        require(open_file_category != nullptr &&
                    gui_forms::has_semantic_state((*open_file_category).states,
                                                  gui_forms::SemanticState::expanded) &&
                    !gui_forms::has_semantic_state((*open_file_category).states,
                                                   gui_forms::SemanticState::selected) &&
                    selected_home_category != nullptr &&
                    gui_forms::has_semantic_state((*selected_home_category).states,
                                                  gui_forms::SemanticState::selected) &&
                    !gui_forms::has_semantic_state((*selected_home_category).states,
                                                   gui_forms::SemanticState::expanded),
                diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }
    const std::string expected_initial_view =
        (*objects).view_mode.read() == gui_forms::ObjectViewMode::details ? "Details" : "Small icons";
    const std::shared_ptr<gui_forms::Command> icons_command =
        file_manager::ApplicationInteractionProbe::command(*application, "view.small-icons");
    const std::shared_ptr<gui_forms::Command> details_command =
        file_manager::ApplicationInteractionProbe::command(*application, "view.details");
    if ((*view_button).text.read() != "View" ||
        (*view_button).accessible_description.read().find(expected_initial_view) == std::string::npos ||
        !icons_command || !details_command ||
        (*icons_command).state().checked !=
            ((*objects).view_mode.read() == gui_forms::ObjectViewMode::icons) ||
        (*details_command).state().checked !=
            ((*objects).view_mode.read() == gui_forms::ObjectViewMode::details)) {
        throw std::runtime_error("permanent View shelf truth mismatch: text=\"" +
                                 std::string((*view_button).text.read()) + "\" description=\"" +
                                 std::string((*view_button).accessible_description.read()) +
                                 "\" object-mode=" + expected_initial_view);
    }
    {
        const std::string diagnostic =
            "read-only mutation commands must remain visible but refuse invocation";
        require((*move_copy_button).effectively_visible() &&
                    (*delete_button).effectively_visible() &&
                    !(*move_copy_button).effectively_enabled() &&
                    !(*delete_button).effectively_enabled(),
                diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*move_copy_button).stable_id().value(), gui_forms::SemanticAction::show_menu);
        require(!semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            (*delete_button).stable_id().value(), gui_forms::SemanticAction::press);
        require(!semantic_action_handled_2, diagnostic);
    }
    ImageRecordingPainter closed_view_painter{};
    (*view_button).on_paint(closed_view_painter, (*view_button).committed_arranged_bounds());
    {
        const std::string diagnostic =
            "focused View drop-down must open through the composed Alt+Down route";
        const bool focus_requested = (*window).request_focus(view_button);
        require(focus_requested, diagnostic);
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::down, gui_forms::Modifier::alt});
        require(key_handled, diagnostic);
    }
    ImageRecordingPainter open_view_painter{};
    (*view_button).on_paint(open_view_painter, (*view_button).committed_arranged_bounds());
    require(gui_forms::has_semantic_state((*view_button).semantic_descriptor().states,
                                          gui_forms::SemanticState::expanded) &&
                open_view_painter.lines == closed_view_painter.lines + 1U,
            "open View must add expanded semantics and one bounded bottom-edge cue");
    {
        const std::string diagnostic = "View shelf popup must switch to small icons";
        require((*window).find("fm.shelf.view.popup.row.small-icons") != nullptr &&
                    (*view_button).drop_down_open(),
                diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.shelf.view.popup.row.small-icons", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require((*objects).view_mode.read() == gui_forms::ObjectViewMode::icons &&
                    !(*view_button).drop_down_open(),
                diagnostic);
    }
    ImageRecordingPainter reclosed_view_painter{};
    (*view_button).on_paint(reclosed_view_painter, (*view_button).committed_arranged_bounds());
    require(!gui_forms::has_semantic_state((*view_button).semantic_descriptor().states,
                                           gui_forms::SemanticState::expanded) &&
                reclosed_view_painter.lines == closed_view_painter.lines,
            "closed View must remove expanded semantics and its bottom-edge cue");
    {
        const std::string diagnostic =
            "View shelf command must keep its prototype label while checked mode and accessibility "
            "move to Details";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*view_button).stable_id().value(), gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.shelf.view.popup.row.details", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*objects).view_mode.read() == gui_forms::ObjectViewMode::details &&
                    (*view_button).text.read() == "View" &&
                    (*view_button).accessible_description.read().find("Details") != std::string::npos,
                diagnostic);
    }

    click(*window, (*sort_button).stable_id().value());
    {
        const std::string diagnostic = "Sort shelf popup must invoke a concrete sort command";
        require((*window).find("fm.shelf.sort.popup.row.kind") != nullptr, diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.shelf.sort.popup.row.kind", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    require((*sort_button).text.read() == "Sort: Type",
            "Sort command must publish its current retained state");

    {
        const std::string diagnostic = "Properties shelf command must be invokable";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.commands.arrange-group.actions.settings",
            gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    const gui_forms::Control::Ptr focused = (*window).focused_control();
    require(focused && (*focused).stable_id().value() == "fm.selection.properties",
            "Properties must reveal and focus the factual inspector");

    (*window).resize({400.0, 850.0});
    (*window).perform_layout();
    require((*selection_group).visible.read() && !(*selection_group).layout_collapsed() &&
                (*arrange_group).visible.read() && (*arrange_group).layout_collapsed() &&
                (*more).visible.read() && !(*more).layout_collapsed() && (*more).text.read() == "More" &&
                (*selection_caption).effectively_visible() &&
                !(*arrange_caption).effectively_visible(),
            "medium shelf must retain Selection and collapse lower-priority Arrange into More");
    {
        const std::string diagnostic =
            "medium shelf overflow must expose every hidden Arrange command";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.commands.overflow", gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.shelf.more-menu.popup.row.view") &&
                    (*window).find("fm.shelf.more-menu.popup.row.sort") &&
                    (*window).find("fm.shelf.more-menu.popup.row.properties"),
                diagnostic);
    }
    {
        const std::string diagnostic =
            "overflow Properties must share the permanent command authority";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.shelf.more-menu.popup.row.properties", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }

    (*window).resize({220.0, 850.0});
    (*window).perform_layout();
    require((*selection_group).visible.read() && (*selection_group).layout_collapsed() &&
                (*arrange_group).visible.read() && (*arrange_group).layout_collapsed() &&
                (*more).visible.read() && !(*more).layout_collapsed() && (*more).text.read() == "More",
            "narrow shelf must collapse both command groups into the authored More menu");
    {
        const std::string diagnostic =
            "narrow Commands overflow must retain exactly all five permanent shelf members";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.commands.overflow", gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.shelf.more-menu.popup.row.move-copy") &&
                    (*window).find("fm.shelf.more-menu.popup.row.delete") &&
                    (*window).find("fm.shelf.more-menu.popup.row.view") &&
                    (*window).find("fm.shelf.more-menu.popup.row.sort") &&
                    (*window).find("fm.shelf.more-menu.popup.row.properties"),
                diagnostic);
    }
    {
        const std::string diagnostic = "narrow shelf overflow must close through ordinary Escape";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }

    (*window).resize({150.0, 150.0});
    (*window).perform_layout();
    const std::shared_ptr<gui_forms::MenuStrip> minimum_menu =
        std::dynamic_pointer_cast<gui_forms::MenuStrip>((*window).find("fm.application.menu"));
    require(minimum_menu && (*minimum_menu).effectively_visible() &&
                (*minimum_menu).items().size() == 1U &&
                (*minimum_menu).items().front().stable_id == "fm.menu.compact" &&
                !(*more).effectively_visible(),
            "minimum window must preserve the complete compact menu while collapsing secondary "
            "shelf chrome");

    (*window).resize({1340.0, 850.0});
    (*window).perform_layout();
    require((*selection_group).visible.read() && !(*selection_group).layout_collapsed() &&
                (*arrange_group).visible.read() && !(*arrange_group).layout_collapsed() &&
                (*selection_caption).effectively_visible() &&
                (*arrange_caption).effectively_visible() && (*more).visible.read() &&
                (*more).layout_collapsed() && !(*more).effectively_visible() &&
                (*sort_button).text.read() == "Sort: Type" &&
                (*selection_group).committed_arranged_bounds().width >= 176.0 &&
                (*arrange_group).committed_arranged_bounds().width >= 306.0 &&
                (*move_copy_button).committed_arranged_bounds().height == 48.0 &&
                (*sort_button).committed_arranged_bounds().height == 48.0 &&
                (*arrange_group).committed_arranged_bounds().x >=
                    (*selection_group).committed_arranged_bounds().x +
                        (*selection_group).committed_arranged_bounds().width + 4.0,
            "widening must restore both labelled groups without losing command state");

    {
        const std::string diagnostic =
            "File menu Settings command must open the real settings surface";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.file", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.application.menu.menu.popup.row.file.settings") != nullptr,
                diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.file.settings", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
    }
    const gui_forms::Control::Ptr settings = (*window).find("file-manager-app.shell.settings");
    require(settings && (*settings).visible.read(),
            "Settings command must replace the file surface visibly");
    {
        const std::string diagnostic = "Back to files must restore the file surface";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.settings.actions.back", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require(!(*settings).visible.read(), diagnostic);
    }

    (*application).stop();
}

bool terminal_command_truthful(const gui_forms::Command& command) {
#if defined(__linux__)
    const bool truthful = !command.state().enabled && !command.state().availability_reason.empty();
#else
    const bool truthful = command.state().enabled && command.state().availability_reason.empty();
#endif
    return truthful;
}

void test_application_command_truth_across_files_search_and_settings() {
    TemporaryTree tree_fixture{};
    std::filesystem::create_directories(tree_fixture.root() / "Empty");
    const bool symlink_available = create_fixture_link(tree_fixture.root() / "root.txt",
                                                       tree_fixture.root() / "root-link.txt");
    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(tree_fixture.root(), tree_fixture.quarantine(),
                                                    true, "fixture-root");
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    HostCloseObservation host_observation{*application};
    (*application)
        .bind_host(host_noop,
                   std::bind_front(&HostCloseObservation::request_close, &host_observation));

    std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    std::shared_ptr<gui_forms::TreeView> folder_tree =
        std::dynamic_pointer_cast<gui_forms::TreeView>((*window).find("fm.navigation.tree"));
    std::shared_ptr<gui_forms::CorrespondenceView> correspondence =
        std::dynamic_pointer_cast<gui_forms::CorrespondenceView>(
            (*window).find("fm.search.correspondence"));
    std::shared_ptr<gui_forms::TextBox> search =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.search.current-folder"));
    const std::shared_ptr<gui_forms::TextBox> path_editor =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.path.editor"));
    std::shared_ptr<gui_forms::TextBox> rename =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.operations.rename"));
    std::shared_ptr<gui_forms::Label> status_ready = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.ready"));
    std::shared_ptr<gui_forms::Label> status_summary = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.summary"));
    std::shared_ptr<gui_forms::DropDownButton> view_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.arrange-group.actions.details"));
    std::shared_ptr<gui_forms::DropDownButton> sort_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.arrange-group.actions.refresh"));
    std::shared_ptr<gui_forms::DropDownButton> move_copy_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.selection-group.actions.copy"));
    require(objects && folder_tree && correspondence && search && rename && status_ready &&
                status_summary && view_button && sort_button && move_copy_button,
            "command truth fixture must expose files, search, status, and shelf surfaces");
    std::shared_ptr<gui_forms::Command> open_command =
        file_manager::ApplicationInteractionProbe::command(*application, "file.open");
    std::shared_ptr<gui_forms::Command> back_command =
        file_manager::ApplicationInteractionProbe::command(*application, "go.back");
    std::shared_ptr<gui_forms::Command> icons_command =
        file_manager::ApplicationInteractionProbe::command(*application, "view.small-icons");
    std::shared_ptr<gui_forms::Command> sort_name_command =
        file_manager::ApplicationInteractionProbe::command(*application, "sort.name");
    std::shared_ptr<gui_forms::Command> checksum_command =
        file_manager::ApplicationInteractionProbe::command(*application, "commands.sha256");
    std::shared_ptr<gui_forms::Command> terminal_command =
        file_manager::ApplicationInteractionProbe::command(*application, "commands.terminal");
    std::shared_ptr<gui_forms::Command> copy_path_command =
        file_manager::ApplicationInteractionProbe::command(*application, "commands.copy-path");
    require(open_command && back_command && icons_command && sort_name_command &&
                checksum_command && terminal_command && copy_path_command,
            "command truth fixture must retain canonical Open, Back, View, Sort, SHA-256, "
            "Terminal, and Copy path commands");
    CommandTraceListener trace_listener{};
    const std::vector<gui_forms::CommandInvocation>& command_trace = trace_listener.invocations;
    gui_forms::SubscriptionToken open_trace =
        (*open_command)
            .invoked()
            .subscribe(gui_forms::Delegate<const gui_forms::CommandInvocation&>::bind<
                       CommandTraceListener, &CommandTraceListener::record>(trace_listener));
    gui_forms::SubscriptionToken back_trace =
        (*back_command)
            .invoked()
            .subscribe(gui_forms::Delegate<const gui_forms::CommandInvocation&>::bind<
                       CommandTraceListener, &CommandTraceListener::record>(trace_listener));
    gui_forms::SubscriptionToken copy_path_trace =
        (*copy_path_command)
            .invoked()
            .subscribe(gui_forms::Delegate<const gui_forms::CommandInvocation&>::bind<
                       CommandTraceListener, &CommandTraceListener::record>(trace_listener));
    gui_forms::SubscriptionToken checksum_trace =
        (*checksum_command)
            .invoked()
            .subscribe(gui_forms::Delegate<const gui_forms::CommandInvocation&>::bind<
                       CommandTraceListener, &CommandTraceListener::record>(trace_listener));
    struct CommandFixtureEnumerated final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const bool& symlink_available;
        bool operator()() const {
            const bool ready = has_object_named(*objects, "root.txt") &&
                               has_object_named(*objects, "Documents") &&
                               has_object_named(*objects, "Empty") &&
                               (!symlink_available || has_object_named(*objects, "root-link.txt"));
            return ready;
        }
    };
    require_eventually(*application, CommandFixtureEnumerated{objects, symlink_available},
                       "command truth fixture must enumerate the protected root");
    require_unique_semantic_ids(*window);
    require((*icons_command).state().enabled &&
                (*icons_command).state().availability_reason.empty() &&
                (*sort_name_command).state().enabled &&
                (*sort_name_command).state().availability_reason.empty(),
            "enabled ordinary folder View and Sort commands must not retain a disabled-search "
            "explanation");

#if defined(__APPLE__)
    constexpr gui_forms::Modifier primary = gui_forms::Modifier::meta;
#else
    constexpr gui_forms::Modifier primary = gui_forms::Modifier::control;
#endif

    {
        const std::string diagnostic =
            "the advertised primary-modifier+A gesture must execute Select All through the visible "
            "folder surface";
        const bool focus_requested = (*window).request_focus(objects);
        require(focus_requested, diagnostic);
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::a, primary});
        require(key_handled, diagnostic);
        require((*objects).selected_ids().size() == (*objects).items().size(), diagnostic);
    }

    require((*status_ready)
                    .text.read()
                    .starts_with(std::to_string((*objects).items().size()) + " selected") &&
                (*status_summary).text.read().starts_with(file_manager::path_utf8(tree_fixture.root())),
            "ordinary selection status must count objects and retain the exact current folder");
    {
        const std::string diagnostic =
            "primary-modifier+L must focus the exact editable folder path";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::l, primary});
        require(key_handled, diagnostic);
        require((*window).focused_control() == path_editor && (*path_editor).visible.read() &&
                    (*path_editor).text.read() == file_manager::path_utf8(tree_fixture.root()),
                diagnostic);
    }
    (*path_editor).text = "unfinished folder draft";
    {
        const std::string diagnostic =
            "repeating primary-modifier+L must select the existing draft without replacing it";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::l, primary});
        require(key_handled, diagnostic);
        require((*path_editor).selected_text() == "unfinished folder draft", diagnostic);
    }
    const bool draft_refresh_handled =
        (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::f5});
    static_cast<void>(draft_refresh_handled);
    require((*path_editor).text.read() == "unfinished folder draft" && (*path_editor).visible.read(),
            "F5 must preserve an active path draft");
    const std::uint64_t before_refresh =
        file_manager::ApplicationInteractionProbe::applied_generation(*application);
    {
        const std::string diagnostic = "F5 must execute Refresh from the ordinary folder surface";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        const bool focus_requested = (*window).request_focus(objects);
        require(focus_requested, diagnostic);
        const bool key_handled_2 =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::f5});
        require(key_handled_2, diagnostic);
    }
    struct RefreshApplied final {
        file_manager::Application& application;
        std::uint64_t before{};
        bool operator()() const {
            const bool ready =
                file_manager::ApplicationInteractionProbe::applied_generation(application) > before;
            return ready;
        }
    };
    require_eventually(*application, RefreshApplied{*application, before_refresh},
                       "F5 must publish a fresh directory enumeration");

    const std::string root_file = object_id(*objects, "root.txt");
    std::shared_ptr<gui_forms::PropertyList> selection_properties =
        std::dynamic_pointer_cast<gui_forms::PropertyList>(
            (*window).find("fm.selection.properties"));
    {
        const std::string diagnostic =
            "the advertised F2 gesture must begin the shared protected Rename command";
        require(!root_file.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
        require((*status_ready).text.read() == "1 selected · " +
                                              file_manager::format_bytes(std::filesystem::file_size(
                                                  tree_fixture.root() / "root.txt")) +
                                              " in files" &&
                    (*checksum_command).state().enabled &&
                    (*checksum_command).state().availability_reason.empty() &&
                    terminal_command_truthful(*terminal_command),
                diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::f2});
        require(key_handled, diagnostic);
        require((*rename).visible.read() && (*window).focused_control() == rename, diagnostic);
        require((*rename).text.read() == "root.txt" && (*rename).selected_text() == "root",
                "F2 must reveal the extension but initially select only the basename");
    }
    std::shared_ptr<gui_forms::TextBox> expected_sha =
        std::dynamic_pointer_cast<gui_forms::TextBox>(
            selection_properties ? (*selection_properties).editor("fm.property.expected-sha256")
                                 : nullptr);
    require(selection_properties && expected_sha &&
                (*expected_sha).parent() == selection_properties && (*expected_sha).visible.read() &&
                (*expected_sha).enabled.read() && (*expected_sha).maximum_length.read() == 64U,
            "one selected regular file must expose one bounded expected SHA-256 editor owned by "
            "the live PropertyList");
    (*expected_sha).text = std::string(64U, 'a');
    require((*expected_sha).text.read() == std::string(64U, 'a'),
            "expected SHA-256 editor must retain an exact comparison value for the selected "
            "regular file");
    {
        const std::string diagnostic =
            "TextBox must retain first refusal for its own Select All editing chord";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::a, primary});
        require(key_handled, diagnostic);
        require((*rename).selected_text() == "root.txt" && (*objects).selected_ids().size() == 1U,
                diagnostic);
    }
    {
        const std::string diagnostic =
            "Escape must cancel the accelerator-opened Rename transaction";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        require(!(*rename).visible.read(), diagnostic);
    }

    {
        const std::string diagnostic =
            "selected regular file must open its retained object context menu";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
    }
    const gui_forms::Control::Ptr object_menu_panel =
        (*window).find("fm.context.object.popup.panel.0");
    constexpr std::array<std::string_view, 12> object_menu_rows{"open",
                                                                "separator.transfer",
                                                                "copy",
                                                                "move",
                                                                "rename",
                                                                "delete",
                                                                "separator.commands",
                                                                "sha256",
                                                                "terminal",
                                                                "copy-path",
                                                                "separator.properties",
                                                                "properties"};
    require(object_menu_panel &&
                (*object_menu_panel).children().size() == object_menu_rows.size() &&
                has_object_menu_rows(*window, object_menu_rows),
            "object context menu must expose exactly its admitted command and separator rows");
    {
        const std::string diagnostic =
            "object context Copy path row must invoke its shared command";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.context.object.popup.row.copy-path", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require(!command_trace.empty() && command_trace.back().command_id == "commands.copy-path" &&
                    command_trace.back().source_id == "fm.context.object.popup.row.copy-path" &&
                    (*status_ready).text.read() == "Clipboard unavailable",
                diagnostic);
    }
    {
        const std::string diagnostic =
            "object context Properties row must reveal and focus the factual inspector";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.properties", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*window).focused_control() == selection_properties &&
                    (*status_ready).text.read() == "Selection and Properties active",
                diagnostic);
    }
    {
        const std::string diagnostic =
            "object context Copy row must stage the selected exact object";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.copy", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*status_ready).text.read() == "Copy captured · root.txt", diagnostic);
    }
    {
        const std::string diagnostic =
            "object context Move row must stage the selected exact object";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.move", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*status_ready).text.read() == "Move captured · root.txt", diagnostic);
    }
    {
        const std::string diagnostic =
            "object context Rename row must open the bounded editor and cancel cleanly";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.rename", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*rename).visible.read() && (*window).focused_control() == rename &&
                    (*rename).text.read() == "root.txt",
                diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        require(!(*rename).visible.read(), diagnostic);
    }
    {
        const std::string diagnostic =
            "object context Delete row must enter the first recoverable confirmation state";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.delete", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*status_ready).text.read() == "Delete armed · press Delete again for root.txt",
                diagnostic);
    }
    {
        const std::string diagnostic =
            "transfer capture must clear the Delete arm without mutating the fixture";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.copy", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require((*status_ready).text.read() == "Copy captured · root.txt" &&
                    std::filesystem::exists(tree_fixture.root() / "root.txt"),
                diagnostic);
    }
    {
        const std::string diagnostic =
            "object context SHA-256 row must invoke its canonical read-only command";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.context.object.popup.row.sha256", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require(!command_trace.empty() && command_trace.back().command_id == "commands.sha256" &&
                    command_trace.back().source_id == "fm.context.object.popup.row.sha256",
                diagnostic);
    }
    struct ChecksumComparisonReady final {
        const std::shared_ptr<gui_forms::Label>& status_ready;
        const std::shared_ptr<gui_forms::Label>& status_summary;
        bool operator()() const {

            const bool ready = (*status_ready).text.read().starts_with("SHA-256 complete") &&
                               (*status_summary).text.read() == "expected digest did not match";
            return ready;
        }
    };
    require_eventually(*application, ChecksumComparisonReady{status_ready, status_summary},
                       "object context SHA-256 must complete against the selected stable file and "
                       "compare the expected digest");

    const file_manager::DirectoryEntry file_terminal_target =
        file_manager::ApplicationInteractionProbe::terminal_target(*application);
    file_manager::PlatformCommandPlan file_terminal_plan{};
    const file_manager::PlatformCommandResult file_terminal_result =
        file_manager::make_platform_command_plan(
            file_manager::PlatformCommandKind::open_terminal_here, tree_fixture.root(),
            file_terminal_target.path, file_terminal_target.identity, file_terminal_plan);
#if defined(__linux__)
    require(
        file_terminal_target.path == tree_fixture.root() && file_terminal_target.directory &&
            file_terminal_result.code == "terminal-unavailable" &&
            file_terminal_plan.executable.empty() && file_terminal_plan.arguments.empty(),
        "Linux must retain the selected directory but refuse an unconfigured terminal launcher");
#else
#if defined(_WIN32)
    const std::vector<std::string> expected_terminal_arguments{"/D"};
    const bool terminal_executable_matches = file_terminal_plan.executable.filename() == L"cmd.exe";
#else
    const std::vector<std::string> expected_terminal_arguments{
        "/usr/bin/open", "-a", "Terminal", file_terminal_plan.selected_path.string()};
    const bool terminal_executable_matches = file_terminal_plan.executable == "/usr/bin/open";
#endif
    std::error_code terminal_equivalence_error{};
    if (file_terminal_target.path != tree_fixture.root() || !file_terminal_target.directory ||
        file_terminal_result.code != "ok" || !terminal_executable_matches ||
        file_terminal_plan.arguments != expected_terminal_arguments ||
        !std::filesystem::equivalent(file_terminal_plan.selected_path, tree_fixture.root(),
                                     terminal_equivalence_error) ||
        terminal_equivalence_error) {
        throw std::runtime_error(
            "regular-file Terminal fallback mismatch: target=" +
            file_terminal_target.path.string() + " root=" + tree_fixture.root().string() +
            " directory=" + std::to_string(file_terminal_target.directory) + " result=" +
            file_terminal_result.code + " executable=" + file_terminal_plan.executable.string() +
            " argc=" + std::to_string(file_terminal_plan.arguments.size()) + " last=" +
            (file_terminal_plan.arguments.empty() ? std::string("<empty>")
                                                  : file_terminal_plan.arguments.back()));
    }
#endif

#if defined(__APPLE__)
    constexpr std::uint32_t delete_key = gui_forms::PhysicalKey::backspace;
#else
    constexpr std::uint32_t delete_key = gui_forms::PhysicalKey::delete_forward;
#endif
    {
        const std::string diagnostic = "the advertised Delete gesture must enter the same two-step "
                                       "recoverable quarantine flow";
        const bool focus_requested = (*window).request_focus(objects);
        require(focus_requested, diagnostic);
        const bool key_handled = (*window).dispatch_key({gui_forms::KeyAction::down, delete_key});
        require(key_handled, diagnostic);
        require((*status_ready).text.read().starts_with("Delete armed"), diagnostic);
    }

    {
        const std::string diagnostic =
            "Home Move / copy submenu must invoke the protected staged Copy command";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.home", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.home.move-copy", gui_forms::SemanticAction::expand);
        require(semantic_action_handled_2, diagnostic);
        const bool semantic_action_handled_3 = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.home.copy", gui_forms::SemanticAction::press);
        require(semantic_action_handled_3, diagnostic);
    }
    (*objects).clear_selection();
    require((*objects).selected_ids().empty() && !(*move_copy_button).enabled.read(),
            "staged Paste must not enable the Paste-free Move/Copy dropdown when no object is "
            "selected");
    (*window).resize({220.0, 850.0});
    (*window).perform_layout();
    {
        const std::string diagnostic =
            "narrow staged-transfer fixture must open the permanent Commands projection";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.commands.overflow", gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
    }
    gui_forms::SemanticSnapshot narrow_semantics = (*window).semantic_snapshot();
    {
        std::unordered_set<std::string> identities{};
        require_unique_semantic_ids(narrow_semantics.roots, identities);
    }
    const gui_forms::SemanticNode* empty_move_copy =
        find_semantic(narrow_semantics.roots, "fm.shelf.more-menu.popup.row.move-copy");
    {
        const std::string diagnostic =
            "narrow Move/Copy submenu must be disabled when neither contained transfer command is "
            "actionable";
        require(empty_move_copy && (*empty_move_copy).actions.empty() &&
                    (*empty_move_copy).description.find("No commands are currently available") !=
                        std::string::npos,
                diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.shelf.more-menu.popup.row.move-copy", gui_forms::SemanticAction::expand);
        require(!semantic_action_handled, diagnostic);
    }
    {
        const std::string diagnostic =
            "narrow staged-transfer Commands projection must close through Escape";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }
    (*window).resize({1340.0, 850.0});
    (*window).perform_layout();
    const std::string documents = object_id(*objects, "Documents");
    const std::string documents_tree = tree_id(*folder_tree, "Documents");
    require(
        !documents_tree.empty() && documents_tree != documents,
        "tree and object presentations of one folder must own distinct global semantic identities");
    {
        const std::string diagnostic =
            "expected SHA-256 carryover fixture must restore one regular-file selection";
        require(!documents.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(root_file, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
        require((*expected_sha).enabled.read(), diagnostic);
    }
    (*expected_sha).text = std::string(64U, 'a');
    {
        const std::string diagnostic =
            "expected SHA-256 input must not carry from one filesystem object to a selected folder";
        require((*expected_sha).text.read() == std::string(64U, 'a'), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(documents, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
        require((*expected_sha).text.read().empty() && !(*expected_sha).enabled.read(), diagnostic);
    }
    const file_manager::DirectoryEntry directory_terminal_target =
        file_manager::ApplicationInteractionProbe::terminal_target(*application);
    require(directory_terminal_target.path == tree_fixture.root() / "Documents" &&
                directory_terminal_target.directory &&
                directory_terminal_target.kind == file_manager::EntryKind::folder,
            "Terminal Here must prefer the exact selected nonsymlink directory");
    {
        const std::string diagnostic =
            "the advertised Enter gesture must execute Open on the focused folder object";
        require((*window).focused_control() == objects, diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "inside.txt"},
                       "Enter Open must navigate to the real Documents folder");
    if (command_trace.empty() || command_trace.back().command_id != "file.open" ||
        command_trace.back().source_id != "fm.objects.activation") {
        throw std::runtime_error(
            "Enter canonical Open trace mismatch: count=" + std::to_string(command_trace.size()) +
            " last-command=" +
            (command_trace.empty() ? std::string("<none>") : command_trace.back().command_id) +
            " last-source=" +
            (command_trace.empty() ? std::string("<none>") : command_trace.back().source_id));
    }
    {
        const std::string diagnostic =
            "the advertised primary-modifier+V gesture must execute the enabled Paste command";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::v, primary});
        require(key_handled, diagnostic);
    }
    struct PastedFilePublished final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const TemporaryTree& tree_fixture;
        bool operator()() const {
            const bool ready =
                std::filesystem::exists(tree_fixture.root() / "Documents" / "root.txt") &&
                has_object_named(*objects, "root.txt");
            return ready;
        }
    };
    require_eventually(
        *application, PastedFilePublished{objects, tree_fixture},
        "shortcut Paste must publish the staged file and refresh the visible destination");

    {
        const std::string diagnostic =
            "Alt+Left must execute the shared Back command from the object surface";
        const bool focus_requested = (*window).request_focus(objects);
        require(focus_requested, diagnostic);
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::left, gui_forms::Modifier::alt});
        require(key_handled, diagnostic);
    }
    struct ShortcutBackReady final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        bool operator()() const {
            const bool ready = has_object_named(*objects, "Documents") &&
                               !has_object_named(*objects, "inside.txt");
            return ready;
        }
    };
    require_eventually(*application, ShortcutBackReady{objects},
                       "Back shortcut must restore the previous real folder");
    require(!command_trace.empty() && command_trace.back().command_id == "go.back" &&
                command_trace.back().source_id == "fm.accelerator.go.back",
            "Back shortcut must publish the canonical navigation command identity");
    {
        const std::string diagnostic = "Alt+Right must execute the shared Forward command";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::right, gui_forms::Modifier::alt});
        require(key_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "inside.txt"},
                       "Forward shortcut must restore the next real folder");
    {
        const std::string diagnostic = "Alt+Up must execute the shared bounded Up command";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::up, gui_forms::Modifier::alt});
        require(key_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "Documents"},
                       "Up shortcut must return to the admitted parent");

    const std::string empty = object_id(*objects, "Empty");
    {
        const std::string diagnostic =
            "empty-folder fixture must open through the same command accelerator";
        require(!empty.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(empty, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct EmptyFolderReady final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        bool operator()() const {
            const bool ready = (*objects).items().empty();
            return ready;
        }
    };
    require_eventually(*application, EmptyFolderReady{objects},
                       "empty folder must publish an actually empty visible ObjectView");
    {
        const std::string diagnostic = "Edit menu must remain an honest surface in an empty folder";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.edit", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    gui_forms::SemanticSnapshot semantics = (*window).semantic_snapshot();
    const gui_forms::SemanticNode* empty_select_all =
        find_semantic(semantics.roots, "fm.application.menu.menu.popup.row.edit.select-all");
    {
        const std::string diagnostic =
            "empty-folder Select All must explain and enforce its disabled state";
        require(empty_select_all &&
                    !gui_forms::has_semantic_state((*empty_select_all).states,
                                                   gui_forms::SemanticState::enabled) &&
                    (*empty_select_all).description.find("no visible objects") !=
                        std::string::npos &&
                    !has_action(*empty_select_all, gui_forms::SemanticAction::press),
                diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.edit.select-all", gui_forms::SemanticAction::press);
        require(!semantic_action_handled, diagnostic);
    }
    {
        const std::string diagnostic =
            "disabled empty-folder Select All shortcut must perform no work";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        const bool key_handled_2 = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::a, primary});
        require(!key_handled_2, diagnostic);
    }
    {
        const std::string diagnostic = "Alt+Up must leave the empty child folder";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::up, gui_forms::Modifier::alt});
        require(key_handled, diagnostic);
    }
    require_eventually(*application, ObjectNamed{*objects, "root.txt"},
                       "returning to the root must restore nonempty folder commands");

    if (symlink_available) {
        const std::string symlink = object_id(*objects, "root-link.txt");
        {
            const std::string diagnostic =
                "symlink refusal requires one exact selected symlink identity";
            require(!symlink.empty(), diagnostic);
            const bool semantic_action_handled =
                (*window).perform_semantic_action(symlink, gui_forms::SemanticAction::select);
            require(semantic_action_handled, diagnostic);
        }
        const std::size_t invocation_count = command_trace.size();
        {
            const std::string diagnostic =
                "selected symlink must open the same retained object context surface";
            const bool semantic_action_handled =
                (*window).perform_semantic_action(symlink, gui_forms::SemanticAction::show_menu);
            require(semantic_action_handled, diagnostic);
        }
        semantics = (*window).semantic_snapshot();
        const gui_forms::SemanticNode* symlink_context_open =
            find_semantic(semantics.roots, "fm.context.object.popup.row.open");
        {
            const std::string diagnostic =
                "semantic symlink activation must remain visible but cannot bypass the disabled "
                "canonical Open command";
            require(symlink_context_open &&
                        !gui_forms::has_semantic_state((*symlink_context_open).states,
                                                       gui_forms::SemanticState::enabled) &&
                        (*symlink_context_open).description.find("Symbolic-link") !=
                            std::string::npos &&
                        !has_action(*symlink_context_open, gui_forms::SemanticAction::press),
                    diagnostic);
            const bool semantic_action_handled = (*window).perform_semantic_action(
                "fm.context.object.popup.row.open", gui_forms::SemanticAction::press);
            require(!semantic_action_handled, diagnostic);
            const bool key_handled = (*window).dispatch_key(
                {gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
            require(key_handled, diagnostic);
            require(!(*open_command).state().enabled &&
                        (*open_command).state().availability_reason.find("Symbolic-link") !=
                            std::string::npos,
                    diagnostic);
            const bool semantic_action_handled_2 =
                (*window).perform_semantic_action(symlink, gui_forms::SemanticAction::press);
            require(semantic_action_handled_2, diagnostic);
            require(command_trace.size() == invocation_count &&
                        has_object_named(*objects, "root-link.txt"),
                    diagnostic);
        }
    }

    const std::uint64_t synthetic_generation =
        file_manager::ApplicationInteractionProbe::show_search_results(
            *application, "root",
            {{"root.txt", tree_fixture.root() / "root.txt", "file", 5U, false}});
    require((*correspondence).visible.read() && !(*objects).visible.read() && !(*view_button).enabled.read() &&
                !(*sort_button).enabled.read(),
            "correspondence search must disable permanent folder-only View and Sort controls");
    require_unique_semantic_ids(*window);
    (*window).perform_layout();
    const std::string correspondence_result = (*correspondence).items().front().stable_id;
    {
        const std::string diagnostic =
            "search background context fixture must start with one synchronized visible result "
            "selection";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            correspondence_result, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
        require((*correspondence).selected_id.read() == correspondence_result &&
                    (*objects).selected_id.read() == correspondence_result,
                diagnostic);
    }
    const gui_forms::Rect correspondence_bounds = (*correspondence).absolute_bounds();
    const std::optional<gui_forms::Rect> correspondence_row =
        (*correspondence).item_bounds(correspondence_result);
    require(correspondence_row.has_value(),
            "search background fixture requires one realized result row");
    const gui_forms::Point correspondence_background{
        correspondence_bounds.x + correspondence_bounds.width * .5,
        correspondence_bounds.y + (*correspondence_row).y + (*correspondence_row).height + 8.0};
    const bool background_down = (*window).dispatch_pointer({gui_forms::PointerAction::down,
                                                             gui_forms::PointerButton::secondary,
                                                             correspondence_background});
    const bool background_up = (*window).dispatch_pointer({gui_forms::PointerAction::up,
                                                           gui_forms::PointerButton::secondary,
                                                           correspondence_background});
    const bool has_new_folder =
        (*window).find("fm.context.background.popup.row.new-folder") != nullptr;
    const bool has_properties =
        (*window).find("fm.context.background.popup.row.properties") != nullptr;
    const bool has_open = (*window).find("fm.context.background.popup.row.open") != nullptr;
    if (!background_down || !background_up || !(*correspondence).selected_id.read().empty() ||
        !(*objects).selected_ids().empty() || !has_new_folder || !has_properties || has_open) {
        throw std::runtime_error(
            "empty search background context mismatch: down=" + std::to_string(background_down) +
            " up=" + std::to_string(background_up) +
            " correspondence-selection=" + std::string((*correspondence).selected_id.read()) +
            " object-selection=" + std::string((*objects).selected_id.read()) +
            " new-folder=" + std::to_string(has_new_folder) +
            " properties=" + std::to_string(has_properties) + " open=" + std::to_string(has_open) +
            " control=" + std::to_string(correspondence_bounds.x) + "," +
            std::to_string(correspondence_bounds.y) + "," +
            std::to_string(correspondence_bounds.width) + "," +
            std::to_string(correspondence_bounds.height) +
            " point=" + std::to_string(correspondence_background.x) + "," +
            std::to_string(correspondence_background.y) +
            " row=" + std::to_string((*correspondence_row).x) + "," +
            std::to_string((*correspondence_row).y) + "," +
            std::to_string((*correspondence_row).width) + "," +
            std::to_string((*correspondence_row).height));
    }
    {
        const std::string diagnostic =
            "search background menu must close through Escape and restore focus to the visible "
            "correspondence surface";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        require((*window).focused_control() == correspondence, diagnostic);
    }
    {
        const std::string diagnostic = "Edit menu must expose the search-context command state";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.edit", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    semantics = (*window).semantic_snapshot();
    const gui_forms::SemanticNode* search_select_all =
        find_semantic(semantics.roots, "fm.application.menu.menu.popup.row.edit.select-all");
    require(search_select_all &&
                (*search_select_all).description.find("one factual selection") !=
                    std::string::npos &&
                !has_action(*search_select_all, gui_forms::SemanticAction::press),
            "search Select All must be disabled with its single-selection authority reason");
    {
        const std::string diagnostic =
            "search correspondence must not pretend to execute Select All";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
        const bool focus_requested = (*window).request_focus(correspondence);
        require(focus_requested, diagnostic);
        const bool key_handled_2 = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::a, primary});
        require(!key_handled_2, diagnostic);
    }

    {
        const std::string diagnostic =
            "Refresh in search must repeat the Engine query without clearing or replacing the "
            "visible surface";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.view", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.view.refresh", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require(file_manager::ApplicationInteractionProbe::search_generation(*application) >
                        synthetic_generation &&
                    file_manager::ApplicationInteractionProbe::search_showing(*application) &&
                    file_manager::ApplicationInteractionProbe::search_loading(*application) &&
                    file_manager::ApplicationInteractionProbe::filter(*application) == "root" &&
                    (*search).text.read() == "root",
                diagnostic);
    }

    {
        const std::string diagnostic = "Settings menu row must open the owned settings surface";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.file", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.file.settings", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require(file_manager::ApplicationInteractionProbe::settings_open(*application), diagnostic);
    }
    {
        const std::string diagnostic =
            "persistent File menu must expose settings-context command truth";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.file", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    require_unique_semantic_ids(*window);
    semantics = (*window).semantic_snapshot();
    const gui_forms::SemanticNode* settings_back =
        find_semantic(semantics.roots, "fm.application.menu.menu.popup.row.file.settings");
    const gui_forms::SemanticNode* settings_open =
        find_semantic(semantics.roots, "fm.application.menu.menu.popup.row.file.choose-open");
    {
        const std::string diagnostic = "Settings must disable hidden-workspace Open and accurately "
                                       "name its one return command";
        require(settings_back && (*settings_back).name == "Back to files" && settings_open &&
                    !has_action(*settings_open, gui_forms::SemanticAction::press) &&
                    (*settings_open).description.find("Return to Files") != std::string::npos,
                diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.file.settings", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require(!file_manager::ApplicationInteractionProbe::settings_open(*application) &&
                    (*window).focused_control() == correspondence,
                diagnostic);
    }

    {
        const std::string diagnostic =
            "search Escape must clear the query through the retained TextBox contract";
        const bool focus_requested = (*window).request_focus(search);
        require(focus_requested, diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }
    struct FilesSurfaceRestored final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<gui_forms::CorrespondenceView>& correspondence;
        bool operator()() const {
            const bool ready = (*objects).visible.read() && !(*correspondence).visible.read() &&
                               has_object_named(*objects, "root.txt");
            return ready;
        }
    };
    require_eventually(*application, FilesSurfaceRestored{objects, correspondence},
                       "clearing search must restore the nonempty folder surface");
    require((*window).focused_control() == objects,
            "leaving correspondence search must focus the visible ObjectView");
    {
        const std::string diagnostic = "Edit menu must reopen after leaving search";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.edit", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    semantics = (*window).semantic_snapshot();
    const gui_forms::SemanticNode* restored_select_all =
        find_semantic(semantics.roots, "fm.application.menu.menu.popup.row.edit.select-all");
    require(restored_select_all &&
                gui_forms::has_semantic_state((*restored_select_all).states,
                                              gui_forms::SemanticState::enabled) &&
                has_action(*restored_select_all, gui_forms::SemanticAction::press) &&
                host_observation.close_requests == 0U,
            "nonempty Files must restore the same actionable Select All command without spuriously "
            "closing the window");

    {
        const std::string diagnostic =
            "Edit popup must dismiss before moving semantic focus to Help";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }
    const bool help_opened =
        (*window).perform_semantic_action("fm.menu.help", gui_forms::SemanticAction::expand);
    const bool about_invoked = (*window).perform_semantic_action(
        "fm.application.menu.menu.popup.row.help.about", gui_forms::SemanticAction::press);
    require(help_opened && about_invoked &&
                (*status_ready).text.read() == "File Manager · " FILE_MANAGER_VERSION &&
                (*status_summary).text.read() == "local filesystem authority · GUI.Forms + Web.Forms",
            "Help About row must publish the exact build version and local authority even "
            "without a dialog backend; ready=" +
                (*status_ready).text.read() + "; summary=" + (*status_summary).text.read() + "; help=" +
                std::to_string(help_opened) + "; about=" + std::to_string(about_invoked));
    {
        const std::string diagnostic =
            "File Close row must invoke the bound native-close request exactly once";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.file", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.application.menu.menu.popup.row.file.close", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
        require(host_observation.close_requests == 1U, diagnostic);
    }

    (*application).stop();
}

void test_criteria_virtual_folder_is_retained_exact_and_catalogue_only() {
    TemporaryTree tree_fixture{};
    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(tree_fixture.root(), std::nullopt, false,
                                                    "fixture-root");
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);

    std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    std::shared_ptr<gui_forms::InstrumentRack> rack =
        std::dynamic_pointer_cast<gui_forms::InstrumentRack>((*window).find("fm.criteria.rack"));
    gui_forms::Control::Ptr console = (*window).find("fm.criteria.console");
    std::shared_ptr<gui_forms::Label> title =
        std::dynamic_pointer_cast<gui_forms::Label>((*window).find("fm.criteria.title"));
    std::shared_ptr<gui_forms::Label> action_state =
        std::dynamic_pointer_cast<gui_forms::Label>((*window).find("fm.criteria.actions.state"));
    std::shared_ptr<gui_forms::Button> add =
        std::dynamic_pointer_cast<gui_forms::Button>((*window).find("fm.criteria.add"));
    std::shared_ptr<gui_forms::Command> criteria_command =
        file_manager::ApplicationInteractionProbe::command(*application, "view.criteria");
    require(objects && rack && console && title && action_state && add && criteria_command &&
                !(*console).visible.read(),
            "Criteria fixture must own one initially hidden retained console and command");
    require_eventually(*application, ObjectNamed{*objects, "root.txt"},
                       "Criteria fixture must begin from a real enumerated directory");

    file_manager::ApplicationInteractionProbe::enter_criteria(*application);
    (*window).perform_layout();
    require((*console).visible.read() && (*objects).visible.read() && (*objects).items().empty() &&
                !has_object_named(*objects, "root.txt") && (*objects).selected_ids().empty() &&
                !(*std::dynamic_pointer_cast<gui_forms::CorrespondenceView>(
                      (*window).find("fm.search.correspondence")))
                     .visible.read() &&
                (*criteria_command).state().checked && (*rack).modules().size() == 2U &&
                (*rack).modules()[0].stable_id == "fm.criteria.kind" &&
                (*rack).modules()[1].stable_id == "fm.criteria.modified" &&
                (*rack).field_editor("fm.criteria.kind", "field") &&
                (*rack).field_editor("fm.criteria.kind", "operator") &&
                (*rack).field_editor("fm.criteria.kind", "value") &&
                (*window).find("fm.criteria.kind.enable") &&
                (*window).find("fm.criteria.kind.remove") &&
                (*action_state).text.read() == "2 exact filters · catalogue only",
            "Criteria must clear the prior directory immediately and present a checked retained "
            "instrument rack above the ordinary ObjectView with field/operator/value/enable/remove "
            "controls");
    {
        const std::string diagnostic =
            "persistent View menu must expose Criteria as a checked content mode";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.menu.view", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.application.menu.menu.popup.row.view.criteria") != nullptr,
                diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }

    std::optional<std::vector<fileman::orchestrator::SearchExactFilter>> filters =
        file_manager::ApplicationInteractionProbe::criteria_filters(*application);
    require(filters && (*filters).size() == 2U && (*filters)[0].field == "kind" &&
                (*filters)[0].value == "file" && (*filters)[1].field == "modified_after" &&
                (*filters)[1].value == "1767225600000000000",
            "default Kind and Modified modules must compile to exact Engine filters and a UTC day "
            "boundary");

    std::shared_ptr<gui_forms::TextBox> modified_value =
        std::dynamic_pointer_cast<gui_forms::TextBox>(
            (*rack).field_editor("fm.criteria.modified", "value"));
    require(static_cast<bool>(modified_value),
            "Modified criterion must own a retained text editor");
    (*modified_value).text = "2026-02-30";
    filters = file_manager::ApplicationInteractionProbe::criteria_filters(*application);
    require(!filters && (*rack).modules()[1].state == gui_forms::InstrumentModuleState::invalid &&
                !(*rack).modules()[1].fields[2].validation_message.empty(),
            "invalid calendar input must fail locally and mark the retained module invalid");
    (*modified_value).text = "2026-01-01";
    {
        const std::string diagnostic = "Modified module must support retained enable state";
        const bool module_enabled = (*rack).set_module_enabled("fm.criteria.modified", false);
        require(module_enabled, diagnostic);
    }
    filters = file_manager::ApplicationInteractionProbe::criteria_filters(*application);
    require(filters && (*filters).size() == 1U && (*filters).front().field == "kind",
            "disabled criteria must emit no Engine predicate");

    file_manager::ApplicationInteractionProbe::add_criteria_module(*application);
    require(
        (*rack).modules().size() == 3U && (*rack).field_editor("fm.criteria.size", "field") &&
            (*rack).field_editor("fm.criteria.size", "operator") &&
            (*rack).field_editor("fm.criteria.size", "value") && !(*add).enabled.read(),
        "bounded add action must create the third admitted Size module and then disable itself");
    file_manager::ApplicationInteractionProbe::remove_criteria_module(*application,
                                                                      "fm.criteria.kind");
    require((*rack).modules().size() == 2U && !(*rack).field_editor("fm.criteria.kind", "value") &&
                (*add).enabled.read(),
            "remove must delete one retained module and reopen the bounded add action");
    file_manager::ApplicationInteractionProbe::add_criteria_module(*application);
    require(
        (*rack).modules().size() == 3U && (*rack).field_editor("fm.criteria.kind", "value"),
        "add must restore the next missing admitted module rather than duplicate an existing one");

    file_manager::ApplicationInteractionProbe::show_criteria_results(
        *application, "catalogue", 42U,
        {{"stale-name.txt", tree_fixture.root() / "root.txt", "directory", 999U, false},
         {"Documents", tree_fixture.root() / "Documents", "file", 999U, false}});
    (*window).perform_layout();
    require(has_object_named(*objects, "root.txt") && has_object_named(*objects, "Documents") &&
                (*objects).visible.read() &&
                (*title).text.read().find("GENERATION 42") != std::string::npos &&
                (*console).committed_arranged_bounds().height > 90.0 &&
                (*objects).committed_arranged_bounds().y >=
                    (*console).committed_arranged_bounds().height,
            "catalogue Criteria results must remain ordinary selectable objects below a visible "
            "generation-labelled rack");
    const std::uintmax_t factual_size = std::filesystem::file_size(tree_fixture.root() / "root.txt");
    for (const gui_forms::ObjectViewItem& item : (*objects).items()) {
        require(item.cells.size() == 4U, "criteria must publish the same factual Details columns");
        if (item.name == "root.txt") {
            require(item.cells[1U].text == "Document" &&
                        item.cells[2U].text == file_manager::format_bytes(factual_size) &&
                        item.cells[3U].availability == gui_forms::ObjectCellAvailability::available,
                    "catalogue hints must not replace current observed name, type, size or time");
        } else if (item.name == "Documents") {
            require(item.cells[1U].text == "Folder" &&
                        item.cells[2U].availability == gui_forms::ObjectCellAvailability::not_applicable,
                    "current directory type must override a stale catalogue file hint");
        }
    }

    file_manager::ApplicationInteractionProbe::show_criteria_results(
        *application, "live", std::nullopt,
        {{"root.txt", tree_fixture.root() / "root.txt", "file", 5U, false}});
    require(
        (*objects).items().size() == 2U &&
            !file_manager::ApplicationInteractionProbe::criteria_loading(*application),
        "a filtered live-source page must be refused without replacing the last catalogue objects");

    (*window).resize({560.0, 620.0});
    (*window).perform_layout();
    const std::optional<gui_forms::Rect> kind_bounds = (*rack).module_bounds("fm.criteria.kind");
    const std::optional<gui_forms::Rect> size_bounds = (*rack).module_bounds("fm.criteria.size");
    require(kind_bounds && size_bounds &&
                std::max((*kind_bounds).y, (*size_bounds).y) >
                    std::min((*kind_bounds).y, (*size_bounds).y) &&
                (*console).committed_arranged_bounds().height > 150.0,
            "narrow Criteria layout must wrap retained modules and grow the shallow console "
            "instead of clipping them");

    file_manager::ApplicationInteractionProbe::set_criteria_logically_showing(*application, true);
    {
        const std::string diagnostic =
            "checked Criteria command must exit through ordinary navigation";
        const bool command_executed = (*criteria_command).execute("fixture.criteria.exit");
        require(command_executed, diagnostic);
    }
    struct CriteriaExited final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const gui_forms::Control::Ptr& console;
        bool operator()() const {
            const bool ready = !(*console).visible.read() && has_object_named(*objects, "root.txt");
            return ready;
        }
    };
    require_eventually(*application, CriteriaExited{objects, console},
                       "exiting Criteria must restore a real directory ObjectView");
    require(!file_manager::ApplicationInteractionProbe::criteria_showing(*application),
            "ordinary navigation must clear Criteria logical state");
    require_unique_semantic_ids(*window);
    (*application).stop();
}

void test_settings_tabs_and_transaction_actions_are_truthful() {
    TemporaryTree tree_fixture{};
    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(tree_fixture.root(), std::nullopt, false,
                                                    std::string{});
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();

    fileman::orchestrator::SettingsSchemaInfo schema{};
    schema.schema_revision = "fixture-schema";
    schema.fields = {
        {"general.restore_last_location",
         "file_manager",
         "general",
         "settings.general.restore_last_location",
         "boolean",
         true,
         std::nullopt,
         std::nullopt,
         {},
         "none",
         "deferred",
         "session persistence is not admitted"},
        {"appearance.density",
         "file_manager",
         "appearance_access",
         "settings.appearance.density",
         "string",
         std::string("comfortable"),
         std::nullopt,
         std::nullopt,
         {"comfortable", "compact"},
         "window_recompose",
         "available",
         "retained layout density is application-owned"},
    };
    fileman::orchestrator::SettingsSnapshotInfo snapshot{};
    snapshot.schema_revision = schema.schema_revision;
    snapshot.revision = 7U;
    snapshot.recovery_provenance = "fixture";
    snapshot.values = {
        {"general.restore_last_location", true},
        {"appearance.density", std::string("compact")},
    };
    file_manager::ApplicationInteractionProbe::install_settings_state(
        *application, std::move(schema), std::move(snapshot));
    file_manager::ApplicationInteractionProbe::show_settings(*application);
    (*window).perform_layout();

    std::shared_ptr<gui_forms::Button> general = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find("file-manager-app.shell.settings.body.tabs.general"));
    std::shared_ptr<gui_forms::Button> appearance = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find("file-manager-app.shell.settings.body.tabs.appearance"));
    std::shared_ptr<gui_forms::Button> applications = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find("file-manager-app.shell.settings.body.tabs.applications"));
    std::shared_ptr<gui_forms::Button> reset = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find("file-manager-app.shell.settings.actions.reset"));
    std::shared_ptr<gui_forms::Button> cancel = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find("file-manager-app.shell.settings.actions.cancel"));
    std::shared_ptr<gui_forms::Button> apply = std::dynamic_pointer_cast<gui_forms::Button>(
        (*window).find("file-manager-app.shell.settings.actions.apply"));
    std::shared_ptr<gui_forms::Label> status = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.settings.actions.status"));
    require(general && appearance && applications && reset && cancel && apply && status &&
                (*general).selected.read() && !(*appearance).selected.read() && !(*applications).selected.read() &&
                !(*reset).enabled.read() &&
                (*reset).accessible_description.read().find("no available") != std::string::npos,
            "General must begin as the sole selected settings category and cannot reset "
            "deferred-only values");
    const std::optional<gui_forms::ControlStateRecipes> selected_recipes =
        (*general).visual_recipes_override();
    const std::optional<gui_forms::ControlStateRecipes> normal_recipes =
        (*appearance).visual_recipes_override();
    require(selected_recipes && normal_recipes && *selected_recipes != *normal_recipes,
            "settings fixture requires distinct authored selected and ordinary tab recipes");

    {
        const std::string diagnostic =
            "Appearance selection must move retained semantic/visual tab state and enable a "
            "meaningful reset";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*appearance).stable_id().value(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require(!(*general).selected.read() && (*appearance).selected.read() &&
                    (*general).visual_recipes_override() == normal_recipes &&
                    (*appearance).visual_recipes_override() == selected_recipes &&
                    (*reset).enabled.read(),
                diagnostic);
    }
    std::shared_ptr<gui_forms::PropertyList> properties =
        std::dynamic_pointer_cast<gui_forms::PropertyList>(
            (*window).find("fm.settings.properties"));
    {
        const std::string diagnostic =
            "Reset page must act on the visible nondefault typed Appearance value";
        require(properties && property_value(*properties, "appearance.density") == "compact", diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*reset).stable_id().value(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    properties = std::dynamic_pointer_cast<gui_forms::PropertyList>(
        (*window).find("fm.settings.properties"));
    require(properties && property_value(*properties, "appearance.density") == "comfortable" &&
                !(*reset).enabled.read() && (*cancel).enabled.read() && (*apply).enabled.read() &&
                (*status).text.read() == "Page defaults staged · Apply commits them",
            "staged defaults must update the visible value and exact Apply/Cancel/Reset states");
    {
        const std::string diagnostic = "Cancel must discard the staged settings transaction";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*cancel).stable_id().value(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    properties = std::dynamic_pointer_cast<gui_forms::PropertyList>(
        (*window).find("fm.settings.properties"));
    require(properties && property_value(*properties, "appearance.density") == "compact" &&
                (*reset).enabled.read() && !(*cancel).enabled.read() && !(*apply).enabled.read() &&
                (*status).text.read() == "Pending changes cancelled",
            "Cancel must restore committed values and recompute every settings action");

    {
        const std::string diagnostic = "empty Applications category must become the sole selected "
                                       "tab without advertising Reset";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*applications).stable_id().value(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require(!(*general).selected.read() && !(*appearance).selected.read() && (*applications).selected.read() &&
                    !(*reset).enabled.read() &&
                    (*reset).accessible_description.read().find("no available") != std::string::npos,
                diagnostic);
    }
    file_manager::ApplicationInteractionProbe::reset_settings_page(*application);
    require((*status).text.read() == "Page values already match declared defaults" &&
                !(*reset).enabled.read(),
            "defensive no-op Reset must report that no defaults were staged");

    (*application).stop();
}

void test_rename_initial_selection_and_unchanged_name() {
    TemporaryTree fixture{};
    struct RenameCase final {
        std::string name{};
        std::string selection{};
        bool directory{};
    };
    const std::array<RenameCase, 7U> cases{{
        {"root.txt", "root", false}, {"archive.tar.gz", "archive.tar", false},
        {"README", "README", false}, {".gitignore", ".gitignore", false},
        {".config.json", ".config", false}, {"café.txt", "café", false},
        {"Folder.with.dots", "Folder.with.dots", true}
    }};
    for (const RenameCase& item : cases) {
        const std::filesystem::path path = fixture.root() / file_manager::path_from_utf8(item.name);
        if (item.directory) {
            std::filesystem::create_directory(path);
        } else {
            std::ofstream output{path};
            output << "rename fixture\n";
            output.close();
            require(output.good(), "rename fixture must be written completely");
        }
    }
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), fixture.quarantine(), true, std::string{});
    ApplicationStopGuard guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    (*window).perform_layout();
    const std::shared_ptr<gui_forms::ObjectView> objects = std::dynamic_pointer_cast<gui_forms::ObjectView>(
        (*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::TextBox> rename = std::dynamic_pointer_cast<gui_forms::TextBox>(
        (*window).find("fm.operations.rename"));
    const std::shared_ptr<gui_forms::Label> status = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.ready"));
    require(objects && rename && status, "rename fixture controls must exist");
    file_manager::ApplicationInteractionProbe::include_hidden_entries(*application);
    struct RenameEntriesReady final {
        const gui_forms::ObjectView& objects;
        bool operator()() const {
            const bool ready = has_object_named(objects, ".config.json") &&
                               has_object_named(objects, "Folder.with.dots");
            return ready;
        }
    };
    require_eventually(*application, RenameEntriesReady{*objects}, "rename corpus must be visible");
    for (const RenameCase& item : cases) {
        const std::string id = object_id(*objects, item.name);
        const std::filesystem::path path = fixture.root() / file_manager::path_from_utf8(item.name);
        const file_manager::ObjectIdentity before = file_manager::observe_identity(path);
        require(!id.empty(), "rename fixture must have a stable object identity");
        const bool selected = (*window).perform_semantic_action(id, gui_forms::SemanticAction::select);
        require(selected, "rename fixture must accept selection");
        const bool opened = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::f2});
        require(opened && (*rename).visible.read() && (*window).focused_control() == rename,
                "F2 must focus the rename editor");
        require((*rename).text.read() == item.name && (*rename).selected_text() == item.selection,
                "rename must preserve visible suffixes and select the expected UTF-8 basename");
        const bool committed = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(committed && !(*rename).visible.read() && (*window).focused_control() == objects &&
                (*status).text.read() == "Name unchanged" &&
                file_manager::observe_identity(path).same_revision(before),
                "unchanged rename must close quietly, restore focus and preserve the object");
    }
    const std::filesystem::path original_path = fixture.root() / "root.txt";
    const std::filesystem::path renamed_path = fixture.root() / "renamed.txt";
    const file_manager::ObjectIdentity original_identity = file_manager::observe_identity(original_path);
    const std::string original_id = object_id(*objects, "root.txt");
    const bool selected = (*window).perform_semantic_action(original_id, gui_forms::SemanticAction::select);
    const bool opened = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::f2});
    require(selected && opened, "regular-file rename must reopen for keyboard editing");
    const bool typed = (*window).dispatch_text({"renamed"});
    require(typed && (*rename).text.read() == "renamed.txt", "typing the basename must preserve the extension");
    const bool committed = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
    require(committed, "edited rename must accept Enter");
    struct RenamedEntryReady final {
        const gui_forms::ObjectView& objects;
        bool operator()() const {
            const bool ready = has_object_named(objects, "renamed.txt") && !has_object_named(objects, "root.txt");
            return ready;
        }
    };
    require_eventually(*application, RenamedEntryReady{*objects}, "renamed item must appear in the refreshed folder");
    require(file_manager::observe_identity(renamed_path) == original_identity &&
            !std::filesystem::exists(original_path) && (*objects).selected_id.read() == original_id,
            "keyboard rename must preserve identity, extension and selected object");
}

void test_property_name_rename_is_protected_and_collision_safe() {
    TemporaryTree tree_fixture{};
    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(tree_fixture.root(), tree_fixture.quarantine(),
                                                    true, std::string{});
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);

    std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    std::shared_ptr<gui_forms::PropertyList> properties =
        std::dynamic_pointer_cast<gui_forms::PropertyList>(
            (*window).find("fm.selection.properties"));
    require(objects && properties, "protected rename test requires object and property surfaces");
    require_eventually(*application, ObjectNamed{*objects, "root.txt"},
                       "protected root must enumerate before property rename");

    const std::string original_id = object_id(*objects, "root.txt");
    {
        const std::string diagnostic = "property rename requires one selected filesystem object";
        require(!original_id.empty(), diagnostic);
        const bool semantic_action_handled =
            (*window).perform_semantic_action(original_id, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
    }
    std::shared_ptr<gui_forms::TextBox> name_editor =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*properties).editor("fm.property.name"));
    require(name_editor && (*name_editor).enabled.read() &&
                property_value(*properties, "fm.property.name") == "root.txt",
            "Name property must be inset-editable in the protected scope");

    const std::shared_ptr<gui_forms::DropDownButton> move_copy_button =
        std::dynamic_pointer_cast<gui_forms::DropDownButton>(
            (*window).find("file-manager-app.shell.commands.selection-group.actions.copy"));
    {
        const std::string diagnostic =
            "permanent Move/Copy popup must contain only the admitted pair";
        require(move_copy_button && (*move_copy_button).effectively_enabled(), diagnostic);
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*move_copy_button).stable_id().value(), gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
        require((*window).find("fm.shelf.move-copy.popup.row.copy") &&
                    (*window).find("fm.shelf.move-copy.popup.row.move") &&
                    !(*window).find("fm.shelf.move-copy.popup.row.paste"),
                diagnostic);
    }
    {
        const std::string diagnostic = "Move/Copy popup must close through Escape";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }

    (*window).resize({220.0, 850.0});
    (*window).perform_layout();
    {
        const std::string diagnostic = "narrow protected shelf must open its Commands menu";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.commands.overflow", gui_forms::SemanticAction::show_menu);
        require(semantic_action_handled, diagnostic);
    }
    require((*window).find("fm.shelf.more-menu.popup.row.move-copy") != nullptr,
            "narrow Commands menu must retain the Move/Copy member");
    {
        const std::string diagnostic = "narrow Commands Move/Copy member must expand its submenu";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.shelf.more-menu.popup.row.move-copy", gui_forms::SemanticAction::expand);
        require(semantic_action_handled, diagnostic);
    }
    require((*window).find("fm.shelf.more-menu.popup.row.copy") != nullptr,
            "narrow shelf Move/Copy submenu must retain Copy");
    require((*window).find("fm.shelf.more-menu.popup.row.move") != nullptr,
            "narrow shelf Move/Copy submenu must retain Move");
    require((*window).find("fm.shelf.more-menu.popup.row.paste") == nullptr,
            "narrow shelf Move/Copy submenu must not leak Paste into permanent chrome");
    {
        const std::string diagnostic = "narrow protected shelf popup must close through Escape";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
        require(key_handled, diagnostic);
    }
    (*window).resize({1340.0, 850.0});
    (*window).perform_layout();

    {
        const std::string diagnostic = "Name property editor must accept retained focus";
        const bool focus_requested = (*window).request_focus(name_editor);
        require(focus_requested, diagnostic);
    }
    (*name_editor).select_all();
    {
        const std::string diagnostic = "Name property must commit through normal text input";
        const bool text_handled = (*window).dispatch_text({"Documents"});
        require(text_handled, diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct RenameCollisionRefused final {
        const TemporaryTree& tree_fixture;
        const std::shared_ptr<gui_forms::PropertyList>& properties;
        bool operator()() const {

            const bool ready =
                property_value(*properties, "fm.property.name") == "root.txt" &&
                std::filesystem::exists(tree_fixture.root() / "root.txt") &&
                !std::filesystem::exists(tree_fixture.root() / "Documents" / "root.txt");
            return ready;
        }
    };
    require_eventually(*application, RenameCollisionRefused{tree_fixture, properties},
                       "colliding property rename must roll back without moving the object");

    {
        const std::string diagnostic = "Name property editor must recover after a refused rename";
        const bool focus_requested = (*window).request_focus(name_editor);
        require(focus_requested, diagnostic);
    }
    (*name_editor).select_all();
    {
        const std::string diagnostic = "Name property must accept a second collision-free commit";
        const bool text_handled = (*window).dispatch_text({"renamed.txt"});
        require(text_handled, diagnostic);
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct RenamedFilePublished final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const TemporaryTree& tree_fixture;
        bool operator()() const {

            const bool ready = std::filesystem::exists(tree_fixture.root() / "renamed.txt") &&
                               !std::filesystem::exists(tree_fixture.root() / "root.txt") &&
                               has_object_named(*objects, "renamed.txt");
            return ready;
        }
    };
    require_eventually(*application, RenamedFilePublished{objects, tree_fixture},
                       "successful property rename must refresh the real protected directory");

    (*application).stop();
}

void adaptive_noop() {}

void require_inside(const gui_forms::Control::Ptr& control, const gui_forms::Size viewport,
                    const double minimum_height, const std::string& label) {
    const gui_forms::Rect rectangle = (*control).absolute_bounds();
    require((*control).effectively_visible() && rectangle.x >= -0.01 && rectangle.y >= -0.01 &&
                rectangle.width >= 60.0 && rectangle.height >= minimum_height &&
                rectangle.x + rectangle.width <= viewport.width + 0.01 &&
                rectangle.y + rectangle.height <= viewport.height + 0.01,
            label + " must fit the viewport with usable dimensions: " +
                std::to_string(rectangle.x) + "," + std::to_string(rectangle.y) + "," +
                std::to_string(rectangle.width) + "," + std::to_string(rectangle.height));
}

void test_adaptive_layout_preserves_fields_commands_and_selection() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false,
                                                    "fixture-adaptive-root");
    ApplicationStopGuard stop_guard(*application);
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(adaptive_noop, adaptive_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    require_eventually(
        *application,
        std::bind_front(has_object_named, std::cref(*objects), std::string_view("root.txt")),
        "adaptive fixture must enumerate");
    const gui_forms::Control::Ptr path_host =
        (*window).find("file-manager-app.shell.location.path-host");
    const gui_forms::Control::Ptr search_host =
        (*window).find("file-manager-app.shell.location.search-host");
    const gui_forms::Control::Ptr preview = (*window).find(
        "file-manager-app.shell.workspace.selection.inspector.facts.preview.surface");
    const std::shared_ptr<gui_forms::TextBox> path =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.path.editor"));
    const std::shared_ptr<gui_forms::TextBox> search =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.search.current-folder"));
    const std::shared_ptr<gui_forms::MenuStrip> menu =
        std::dynamic_pointer_cast<gui_forms::MenuStrip>((*window).find("fm.application.menu"));
    const std::string selected = object_id(*objects, "root.txt");
    {
        const std::string diagnostic = "adaptive fixture selection";
        const bool semantic_action_handled =
            (*window).perform_semantic_action(selected, gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
    }
#if defined(__APPLE__)
    constexpr gui_forms::Modifier primary = gui_forms::Modifier::meta;
#else
    constexpr gui_forms::Modifier primary = gui_forms::Modifier::control;
#endif
    for (const double scale : {1.0, 1.5, 2.0}) {
        (*window).set_scale(scale);
        for (const gui_forms::Size size : {gui_forms::Size{150, 150},
                                           {360, 260},
                                           {540, 620},
                                           {800, 320},
                                           {1340, 850},
                                           {1920, 1080}}) {
            (*window).resize(size);
            (*window).perform_layout();
            if ((*objects).absolute_bounds().height < 64.0) {
                const std::shared_ptr<gui_forms::ResponsiveTrackPanel> shell =
                    std::dynamic_pointer_cast<gui_forms::ResponsiveTrackPanel>(
                        (*window).find("file-manager-app.shell"));
                const gui_forms::ResponsiveLayoutSnapshot snapshot = (*shell).layout_snapshot();
                std::cerr << "adaptive scale=" << scale << " viewport=" << size.width << ','
                          << size.height << '\n';
                for (const gui_forms::ResponsiveTrackResult& track : snapshot.resolution.tracks) {
                    std::cerr << "track min=" << track.minimum << " allocated=" << track.allocated
                              << " collapsed=" << track.collapsed() << '\n';
                }
            }
            require_inside(objects, size, 64.0, "content");
            require_inside(path_host, size, 28.0, "location field");
            if (size.width >= 420 && size.height >= 360)
                require_inside(search_host, size, 28.0, "search field");
            if (size.width == 540)
                require((*search_host).absolute_bounds().y >=
                            (*path_host).absolute_bounds().y + 30.0,
                        "medium viewport must stack distinct path and query fields");
            require((*objects).selected_id.read() == selected,
                    "resize/DPI transitions must preserve exact selection");
            require((*objects).font.read().size == 13.0 && (*menu).font.read().size == 13.0,
                    "adaptation must not shrink readable fonts");
            if (size.height < 560)
                require(!(*preview).effectively_visible(), "short inspector must compact preview");
        }
    }
    (*window).resize({150, 150});
    (*window).perform_layout();
    require((*menu).items().size() == 1U && (*menu).items().front().items.size() == 7U,
            "compact menu must retain every original menu category");
    {
        const std::string diagnostic =
            "Ctrl/Command+F must reveal and focus search at minimum size";
        const bool focus_requested = (*window).request_focus(objects);
        require(focus_requested, diagnostic);
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::f, primary});
        require(key_handled, diagnostic);
    }
    (*window).perform_layout();
    require_inside(search_host, {150, 150}, 28.0, "minimum search field");
    require((*window).focused_control() == search && !(*path_host).effectively_visible(),
            "minimum search uses its own retained field");
    (*search).text = "unsubmitted query draft";
    {
        const std::string diagnostic =
            "Ctrl/Command+L must return to exact location from minimum search";
        const bool key_handled = (*window).dispatch_key(
            {gui_forms::KeyAction::down, gui_forms::PhysicalKey::l, primary});
        require(key_handled, diagnostic);
    }
    (*window).perform_layout();
    require_inside(path_host, {150, 150}, 28.0, "minimum path editor");
    require((*window).focused_control() == path && !(*search_host).effectively_visible(),
            "path and search remain distinct controls");
    (*path).text = "uncommitted location draft";
    (*window).resize({540, 620});
    (*window).perform_layout();
    require((*path).text.read() == "uncommitted location draft" && (*window).focused_control() == path,
            "reflow must preserve the path draft and focus");
    (*window).resize({1340, 850});
    (*window).perform_layout();
    require((*menu).items().size() == 7U && (*preview).effectively_visible() &&
                (*objects).selected_id.read() == selected &&
                (*search).text.read() == "unsubmitted query draft",
            "wide restoration must recover menu geography, preview and exact selection");
}

void test_installed_criteria_route_when_requested() {
    const char* root_value = std::getenv("FILE_MANAGER_INSTALLED_CRITERIA_ROOT");
    const char* root_id_value = std::getenv("FILE_MANAGER_INSTALLED_CRITERIA_ROOT_ID");
    if (root_value == nullptr && root_id_value == nullptr)
        return;
    require(root_value != nullptr && root_id_value != nullptr,
            "installed Criteria probe requires both root and root ID environment variables");

    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(root_value, std::nullopt, false, root_id_value);
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>(
            (*window).find("fm.objects.current-folder"));
    std::shared_ptr<gui_forms::InstrumentRack> rack =
        std::dynamic_pointer_cast<gui_forms::InstrumentRack>((*window).find("fm.criteria.rack"));
    std::shared_ptr<gui_forms::Label> title =
        std::dynamic_pointer_cast<gui_forms::Label>((*window).find("fm.criteria.title"));
    std::shared_ptr<gui_forms::CorrespondenceView> correspondence =
        std::dynamic_pointer_cast<gui_forms::CorrespondenceView>(
            (*window).find("fm.search.correspondence"));
    std::shared_ptr<gui_forms::PropertyList> properties =
        std::dynamic_pointer_cast<gui_forms::PropertyList>(
            (*window).find("fm.selection.properties"));
    std::shared_ptr<gui_forms::Command> command =
        file_manager::ApplicationInteractionProbe::command(*application, "view.criteria");
    require(objects && rack && title && correspondence && properties && command,
            "installed Criteria probe requires the production retained surface");
    struct InstalledRootReady final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        bool operator()() const {
            const bool ready = !(*objects).items().empty();
            return ready;
        }
    };
    require_eventually(*application, InstalledRootReady{objects},
                       "installed Criteria probe must first enumerate the real root");
    {
        const std::string diagnostic =
            "installed Criteria command must be available for the admitted root";
        const bool command_executed = (*command).execute("installed.criteria.probe");
        require(command_executed, diagnostic);
    }
    struct CatalogueResultsReady final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::criteria_showing(*application) &&
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                !(*objects).items().empty();
            return ready;
        }
    };
    require_eventually(*application, CatalogueResultsReady{objects, application},
                       "installed Criteria route must return real catalogue objects");
    require((*command).state().checked && (*rack).visible.read() && (*objects).visible.read() &&
                !(*correspondence).visible.read() &&
                (*title).text.read().find("CATALOGUE GENERATION ") != std::string::npos,
            "installed Criteria route must remain a generation-labelled ordinary ObjectView");
    const std::string first_file = (*objects).items().front().name;
    std::shared_ptr<gui_forms::ComboBox> kind_value =
        std::dynamic_pointer_cast<gui_forms::ComboBox>(
            (*rack).field_editor("fm.criteria.kind", "value"));
    require(kind_value && (*kind_value).selected_text() == "Files",
            "installed Criteria probe requires the production Kind editor in Files state");
    (*kind_value).selected_index = stxlib::Optional<unsigned long>::of(1U);
    struct CatalogueFoldersReady final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        bool operator()() const {

            const bool ready =
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                !(*objects).items().empty() &&
                std::all_of((*objects).items().begin(), (*objects).items().end(), is_folder_item);
            return ready;
        }
    };
    require_eventually(*application, CatalogueFoldersReady{objects, application},
                       "installed Kind editor must replace file results with catalogue folders");
    const std::string first_folder = (*objects).items().front().name;
    require(first_folder != first_file,
            "installed Kind edit must materially change the rendered result set");
    std::shared_ptr<gui_forms::CheckBox> modified_enable =
        std::dynamic_pointer_cast<gui_forms::CheckBox>(
            (*window).find("fm.criteria.modified.enable"));
    require(modified_enable && (*modified_enable).checked.read(),
            "installed Criteria probe requires the production Modified enable control");
    const std::uint64_t generation_before_disable =
        file_manager::ApplicationInteractionProbe::search_generation(*application);
    (*modified_enable).on_activate();
    struct ModifiedDisabled final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        const std::shared_ptr<gui_forms::InstrumentRack>& rack;
        const std::shared_ptr<gui_forms::CheckBox>& modified_enable;
        const std::uint64_t& generation_before_disable;
        bool operator()() const {

            const std::vector<gui_forms::InstrumentModuleSpec>& modules = (*rack).modules();
            const gui_forms::InstrumentModuleSpec* modified = find_modified_module(modules);
            const bool ready =
                !(*modified_enable).checked.read() && modified != nullptr && !(*modified).enabled &&
                (*modified).status_text == "disabled · no filter emitted" &&
                file_manager::ApplicationInteractionProbe::search_generation(*application) >
                    generation_before_disable &&
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                !(*objects).items().empty();
            return ready;
        }
    };
    require_eventually(
        *application,
        ModifiedDisabled{objects, application, rack, modified_enable, generation_before_disable},
        "installed Modified enable control must reissue a valid Kind-only catalogue request");
    std::shared_ptr<gui_forms::Button> modified_remove =
        std::dynamic_pointer_cast<gui_forms::Button>((*window).find("fm.criteria.modified.remove"));
    std::shared_ptr<gui_forms::Button> add_module =
        std::dynamic_pointer_cast<gui_forms::Button>((*window).find("fm.criteria.add"));
    require(modified_remove && add_module && (*add_module).enabled.read(),
            "installed Criteria probe requires production remove and add controls");
    const std::uint64_t generation_before_remove =
        file_manager::ApplicationInteractionProbe::search_generation(*application);
    {
        const std::string diagnostic =
            "installed Modified remove button must accept semantic press";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.criteria.modified.remove", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct ModifiedRemoved final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        const std::shared_ptr<gui_forms::InstrumentRack>& rack;
        const std::shared_ptr<gui_forms::Button>& add_module;
        const std::uint64_t& generation_before_remove;
        bool operator()() const {

            const bool ready =
                (*rack).modules().size() == 1U &&
                (*rack).modules().front().stable_id == "fm.criteria.kind" &&
                (*add_module).enabled.read() &&
                file_manager::ApplicationInteractionProbe::search_generation(*application) >
                    generation_before_remove &&
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                !(*objects).items().empty();
            return ready;
        }
    };
    require_eventually(
        *application,
        ModifiedRemoved{objects, application, rack, add_module, generation_before_remove},
        "installed Modified remove control must settle a real Kind-only catalogue request");
    const std::uint64_t generation_before_add =
        file_manager::ApplicationInteractionProbe::search_generation(*application);
    {
        const std::string diagnostic = "installed add-module button must accept semantic press";
        const bool semantic_action_handled =
            (*window).perform_semantic_action("fm.criteria.add", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct ModifiedAdded final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        const std::shared_ptr<gui_forms::InstrumentRack>& rack;
        const std::uint64_t& generation_before_add;
        bool operator()() const {

            const bool ready =
                (*rack).modules().size() == 2U &&
                (*rack).modules()[1].stable_id == "fm.criteria.modified" &&
                (*rack).field_editor("fm.criteria.modified", "value") &&
                file_manager::ApplicationInteractionProbe::search_generation(*application) >
                    generation_before_add &&
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                !(*objects).items().empty();
            return ready;
        }
    };
    require_eventually(
        *application, ModifiedAdded{objects, application, rack, generation_before_add},
        "installed add-module control must restore Modified and settle its catalogue request");
    std::shared_ptr<gui_forms::TextBox> modified_value =
        std::dynamic_pointer_cast<gui_forms::TextBox>(
            (*rack).field_editor("fm.criteria.modified", "value"));
    {
        const std::string diagnostic =
            "installed Criteria probe requires the restored Modified text editor";
        require(modified_value != nullptr, diagnostic);
        const bool focus_requested = (*window).request_focus(modified_value);
        require(focus_requested, diagnostic);
    }
    (*modified_value).text = "2026-02-30";
    {
        const std::string diagnostic = "installed Modified editor must commit through Return";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct InvalidDateRefused final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        const std::shared_ptr<gui_forms::InstrumentRack>& rack;
        bool operator()() const {

            const std::vector<gui_forms::InstrumentModuleSpec>& modules = (*rack).modules();
            const gui_forms::InstrumentModuleSpec* modified = find_modified_module(modules);
            const bool ready =
                modified != nullptr &&
                (*modified).state == gui_forms::InstrumentModuleState::invalid &&
                !(*modified).fields[2].validation_message.empty() &&
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                (*objects).items().empty();
            return ready;
        }
    };
    require_eventually(
        *application, InvalidDateRefused{objects, application, rack},
        "installed impossible date must fail locally and clear prior Criteria objects");
    (*modified_value).text = "2026-01-01";
    {
        const std::string diagnostic =
            "installed Modified editor must recommit a valid date through Return";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct ValidDateRecovered final {
        const std::shared_ptr<gui_forms::ObjectView>& objects;
        const std::shared_ptr<file_manager::Application>& application;
        const std::shared_ptr<gui_forms::InstrumentRack>& rack;
        bool operator()() const {

            const std::vector<gui_forms::InstrumentModuleSpec>& modules = (*rack).modules();
            const gui_forms::InstrumentModuleSpec* modified = find_modified_module(modules);
            const bool ready =
                modified != nullptr &&
                (*modified).state == gui_forms::InstrumentModuleState::live &&
                (*modified).fields[2].validation_message.empty() &&
                !file_manager::ApplicationInteractionProbe::criteria_loading(*application) &&
                !(*objects).items().empty() &&
                std::all_of((*objects).items().begin(), (*objects).items().end(), is_folder_item);
            return ready;
        }
    };
    require_eventually(*application, ValidDateRecovered{objects, application, rack},
                       "installed valid date must recover real catalogue folder results");
    const gui_forms::ObjectViewItem selected_result = (*objects).items().front();
    (*objects).selected_id = selected_result.stable_id;
    const std::string expected_location =
        (std::filesystem::path(root_value) / selected_result.name).string();
    struct CatalogueInspectorReady final {
        const std::shared_ptr<gui_forms::PropertyList>& properties;
        const gui_forms::ObjectViewItem& selected_result;
        const std::string& expected_location;
        bool operator()() const {

            const bool ready = property_value(*properties, "fm.property.name") == selected_result.name &&
                               property_value(*properties, "fm.property.kind") == "Folder" &&
                               property_value(*properties, "fm.property.location") == expected_location;
            return ready;
        }
    };
    require_eventually(*application,
                       CatalogueInspectorReady{properties, selected_result, expected_location},
                       "installed Criteria selection must populate the factual retained inspector");
    require_unique_semantic_ids(*window);
    std::cout << "installed criteria route passed: results=" << (*objects).items().size()
              << " first_file=" << first_file << " first_folder=" << first_folder
              << " derivation=\"" << (*title).text.read() << "\"\n";
    (*application).stop();
}

void test_installed_daily_navigation_when_requested() {
    const char* home_value = std::getenv("FILE_MANAGER_INSTALLED_DAILY_HOME");
    const char* descendant_value = std::getenv("FILE_MANAGER_INSTALLED_DAILY_DESCENDANT");
    if (home_value == nullptr && descendant_value == nullptr)
        return;
    require(home_value != nullptr && descendant_value != nullptr,
            "installed daily probe requires both Home and descendant environment variables");

    const std::filesystem::path home = file_manager::canonical_existing_directory(home_value);
    const std::filesystem::path descendant =
        file_manager::canonical_existing_directory(descendant_value);
    require(file_manager::path_is_within(home, descendant) && descendant != home,
            "installed daily descendant must be a real directory below Home");
    const char* process_home = std::getenv("HOME");
    require(process_home != nullptr &&
                file_manager::canonical_existing_directory(process_home) == home,
            "installed daily Home must match the production process HOME");

    std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(home, std::nullopt, false, std::string{});
    ApplicationStopGuard stop_guard(*application);
    std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    std::shared_ptr<gui_forms::BreadcrumbTrail> breadcrumb =
        std::dynamic_pointer_cast<gui_forms::BreadcrumbTrail>((*window).find("fm.path.breadcrumb"));
    std::shared_ptr<gui_forms::TextBox> path_editor =
        std::dynamic_pointer_cast<gui_forms::TextBox>((*window).find("fm.path.editor"));
    std::shared_ptr<gui_forms::TreeView> tree =
        std::dynamic_pointer_cast<gui_forms::TreeView>((*window).find("fm.navigation.tree"));
    std::shared_ptr<gui_forms::Button> root_mode =
        std::dynamic_pointer_cast<gui_forms::Button>((*window).find("fm.navigation.root-mode"));
    std::shared_ptr<gui_forms::Command> home_command =
        file_manager::ApplicationInteractionProbe::command(*application, "go.home");
    require(breadcrumb && path_editor && tree && root_mode && home_command,
            "installed daily probe requires the production navigation surface");
    struct DailyHomeReady final {
        const std::shared_ptr<gui_forms::Button>& root_mode;
        const std::shared_ptr<file_manager::Application>& application;
        const std::filesystem::path& home;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::applied_generation(*application) > 0U &&
                file_manager::ApplicationInteractionProbe::location(*application) == home &&
                (*root_mode).text.read() == "Home";
            return ready;
        }
    };
    require_eventually(*application, DailyHomeReady{root_mode, application, home},
                       "installed daily startup must settle at the real user Home");
    (*window).perform_layout();

    const std::uint64_t home_generation =
        file_manager::ApplicationInteractionProbe::applied_generation(*application);
    {
        const std::string diagnostic =
            "installed daily exact-path editor must open through its retained actuator";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            (*breadcrumb).edit_stable_id(), gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        require((*breadcrumb).editing.read(), diagnostic);
    }
    (*path_editor).text = descendant.string();
    {
        const std::string diagnostic = "installed daily descendant must commit through Return";
        const bool key_handled =
            (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
        require(key_handled, diagnostic);
    }
    struct DailyDescendantReady final {
        const std::shared_ptr<file_manager::Application>& application;
        const std::filesystem::path& descendant;
        const std::uint64_t& home_generation;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::applied_generation(*application) >
                    home_generation &&
                file_manager::ApplicationInteractionProbe::location(*application) == descendant;
            return ready;
        }
    };
    require_eventually(*application, DailyDescendantReady{application, descendant, home_generation},
                       "installed daily direct path must navigate to the real Home descendant");

    {
        const std::string diagnostic =
            "installed daily Back control must be enabled after real navigation";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.location.navigation.back", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct DailyBackReady final {
        const std::shared_ptr<file_manager::Application>& application;
        const std::filesystem::path& home;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::location(*application) == home;
            return ready;
        }
    };
    require_eventually(*application, DailyBackReady{application, home},
                       "installed daily Back must restore real Home");
    {
        const std::string diagnostic = "installed daily Forward control must be enabled after Back";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "file-manager-app.shell.location.navigation.forward", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
    }
    struct DailyForwardReady final {
        const std::shared_ptr<file_manager::Application>& application;
        const std::filesystem::path& descendant;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::location(*application) == descendant;
            return ready;
        }
    };
    require_eventually(*application, DailyForwardReady{application, descendant},
                       "installed daily Forward must restore the real descendant");
    {
        const std::string diagnostic =
            "installed daily Home command must remain available from a descendant";
        const bool command_executed = (*home_command).execute("installed.daily.home");
        require(command_executed, diagnostic);
    }
    struct DailyHomeCommandReady final {
        const std::shared_ptr<file_manager::Application>& application;
        const std::filesystem::path& home;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::location(*application) == home;
            return ready;
        }
    };
    require_eventually(*application, DailyHomeCommandReady{application, home},
                       "installed daily Home command must return to the real user Home");

    {
        const std::string diagnostic = "installed daily root-mode menu must expose real Volumes";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.navigation.root-mode", gui_forms::SemanticAction::press);
        require(semantic_action_handled, diagnostic);
        const bool semantic_action_handled_2 = (*window).perform_semantic_action(
            "fm.navigation.root-mode-menu.popup.row.volumes", gui_forms::SemanticAction::press);
        require(semantic_action_handled_2, diagnostic);
    }
    struct VolumesTreeReady final {
        const std::shared_ptr<gui_forms::TreeView>& tree;
        const std::shared_ptr<gui_forms::Button>& root_mode;
        bool operator()() const {

            const std::optional<gui_forms::TreeViewItem> volumes = tree_item(*tree, "Volumes");
            const bool ready =
                volumes && (*volumes).depth == 0U && (*root_mode).text.read() == "Volumes";
            return ready;
        }
    };
    require_eventually(*application, VolumesTreeReady{tree, root_mode},
                       "installed daily Volumes mode must retain the real root row");
    {
        const std::string diagnostic =
            "installed daily Volumes tree root must accept one-click selection";
        const bool semantic_action_handled = (*window).perform_semantic_action(
            "fm.location.volumes", gui_forms::SemanticAction::select);
        require(semantic_action_handled, diagnostic);
    }
    struct VolumesLocationReady final {
        const std::shared_ptr<file_manager::Application>& application;
        bool operator()() const {

            const bool ready = file_manager::ApplicationInteractionProbe::location(*application) ==
                               std::filesystem::path("/Volumes");
            return ready;
        }
    };
    require_eventually(*application, VolumesLocationReady{application},
                       "installed daily Volumes selection must navigate the real mount root");
    {
        const std::string diagnostic =
            "installed daily Home command must remain available from Volumes";
        const bool command_executed = (*home_command).execute("installed.daily.return-home");
        require(command_executed, diagnostic);
    }
    struct DailyReturnHomeReady final {
        const std::shared_ptr<file_manager::Application>& application;
        const std::filesystem::path& home;
        bool operator()() const {

            const bool ready =
                file_manager::ApplicationInteractionProbe::location(*application) == home;
            return ready;
        }
    };
    require_eventually(*application, DailyReturnHomeReady{application, home},
                       "installed daily Home command must return from Volumes");
    require_unique_semantic_ids(*window);
    std::cout << "installed daily Home/descendant/Volumes navigation passed\n";
    (*application).stop();
}

void test_ordinary_local_actions_outside_launch_root() {
    TemporaryTree fixture{};
    const std::filesystem::path launch = fixture.root() / "Documents";
    const std::filesystem::path repository_marker = fixture.root() / ".git";
    std::filesystem::create_directory(repository_marker);
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(launch, std::nullopt,
            file_manager::OperationPolicy::ordinary_local, std::string{});
    ApplicationStopGuard guard{*application};
    // macOS admits Home, /Volumes and the launch location, not every temporary
    // directory. Admit this generated second location through the test probe;
    // keep the launch root unchanged so ordinary actions must work beyond it.
    file_manager::ApplicationInteractionProbe::admit_fixture_navigation_root(*application, fixture.root());
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    (*window).perform_layout();
    const std::shared_ptr<gui_forms::ObjectView> objects = std::dynamic_pointer_cast<gui_forms::ObjectView>(
        (*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::TextBox> rename = std::dynamic_pointer_cast<gui_forms::TextBox>(
        (*window).find("fm.operations.rename"));
    require(objects && rename, "ordinary fixture must expose file and rename controls");
    file_manager::ApplicationInteractionProbe::navigate(*application, fixture.root());
    struct NamedEntryReady final {
        const gui_forms::ObjectView& objects;
        std::string_view name{};
        bool expected{};
        bool operator()() const {
            const bool present = has_object_named(objects, name);
            const bool ready = present == expected;
            return ready;
        }
    };
    require_eventually(*application, NamedEntryReady{*objects, "root.txt", true},
        "ordinary navigation must leave launch root and enumerate repository contents");
    const std::filesystem::path displayed = file_manager::ApplicationInteractionProbe::location(*application);
    require(displayed == fixture.root() && !file_manager::path_is_within(launch, displayed),
        "ordinary fixture must display the admitted location outside its launch root");
    const std::shared_ptr<gui_forms::Command> create =
        file_manager::ApplicationInteractionProbe::command(*application, "file.new-folder");
    const std::shared_ptr<gui_forms::Command> undo =
        file_manager::ApplicationInteractionProbe::command(*application, "edit.undo");
    require(create && undo && (*create).state().enabled,
        "ordinary New Folder must be available without quarantine or services");
    const bool create_executed = (*create).execute("fixture.ordinary.new-folder");
    require(create_executed, "ordinary New Folder command must execute");
    require_eventually(*application, NamedEntryReady{*objects, "New folder", true},
        "ordinary folder must appear outside the launch root");
    require((*rename).visible.read() && (*rename).text.read() == "New folder",
        "new folder outside launch root must retain selection and begin naming");
    const bool escaped = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::escape});
    require(escaped && !(*rename).visible.read(), "Escape must end automatic folder naming");
    const bool create_undone = (*undo).execute("fixture.ordinary.undo-create");
    require(create_undone, "ordinary folder undo command must execute");
    require_eventually(*application, NamedEntryReady{*objects, "New folder", false},
        "ordinary folder undo must refresh the displayed directory");

    const std::filesystem::path source = fixture.root() / "root.txt";
    const std::filesystem::path destination = fixture.root() / "ordinary.txt";
    const file_manager::ObjectIdentity identity = file_manager::observe_identity(source);
    const std::string id = object_id(*objects, "root.txt");
    const bool selected = (*window).perform_semantic_action(id, gui_forms::SemanticAction::select);
    require(selected, "ordinary rename source must select");
    for (const std::string_view command_id : {"selection.copy", "selection.move", "selection.paste", "selection.delete"}) {
        const std::shared_ptr<gui_forms::Command> command =
            file_manager::ApplicationInteractionProbe::command(*application, command_id);
        require(command && !(*command).state().enabled && !(*command).state().availability_reason.empty(),
            "ordinary transfer/delete commands must remain unavailable with reasons");
    }
    file_manager::ApplicationInteractionProbe::attempt_protected_commands(*application);
    require(!file_manager::ApplicationInteractionProbe::has_pending_transfer(*application) &&
            file_manager::observe_identity(source) == identity,
        "direct protected command methods must not gain ordinary mutation authority");
    const bool rename_opened = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::f2});
    require(rename_opened && (*rename).selected_text() == "root", "ordinary F2 must select the basename");
    const bool typed = (*window).dispatch_text({"ordinary"});
    const bool committed = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
    require(typed && committed, "ordinary rename must accept text and Enter");
    require_eventually(*application, NamedEntryReady{*objects, "ordinary.txt", true},
        "ordinary rename must publish refreshed name");
    require((*objects).selected_id.read() == id && file_manager::observe_identity(destination) == identity,
        "ordinary rename outside launch root must preserve selection and filesystem identity");
    const std::shared_ptr<gui_forms::PropertyList> properties = std::dynamic_pointer_cast<gui_forms::PropertyList>(
        (*window).find("fm.selection.properties"));
    const std::shared_ptr<gui_forms::Label> preview_name = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.workspace.selection.inspector.facts.preview.name"));
    require(properties && preview_name, "ordinary selection must expose property and preview names");
    require(property_value(*properties, "fm.property.name") == "ordinary.txt" && (*preview_name).text.read() == "ordinary.txt",
        "ordinary rename must refresh inspector names while preserving selection identity");
    const bool rename_undone = (*undo).execute("fixture.ordinary.undo-rename");
    require(rename_undone, "ordinary rename Undo must execute");
    require_eventually(*application, NamedEntryReady{*objects, "root.txt", true},
        "ordinary rename Undo must restore original name");
    require(file_manager::observe_identity(source) == identity,
        "ordinary rename Undo must restore the exact source");
    require(property_value(*properties, "fm.property.name") == "root.txt" && (*preview_name).text.read() == "root.txt",
        "ordinary rename Undo must refresh both inspector names");
    const std::shared_ptr<gui_forms::TextBox> name_editor = std::dynamic_pointer_cast<gui_forms::TextBox>(
        (*properties).editor("fm.property.name"));
    require(name_editor && (*name_editor).enabled.read(), "ordinary Name property must be editable");
    const bool property_focused = (*window).request_focus(name_editor);
    (*name_editor).select_all();
    const bool property_typed = (*window).dispatch_text({"property.txt"});
    const bool property_committed = (*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::enter});
    require(property_focused && property_typed && property_committed,
        "ordinary property rename must accept normal keyboard editing");
    require_eventually(*application, NamedEntryReady{*objects, "property.txt", true},
        "ordinary property rename must publish its result");
    require(property_value(*properties, "fm.property.name") == "property.txt" && (*preview_name).text.read() == "property.txt",
        "property rename must refresh the selected preview name");
    const bool property_undone = (*undo).execute("fixture.ordinary.undo-property");
    require(property_undone, "ordinary property rename must grant Undo");
    require_eventually(*application, NamedEntryReady{*objects, "root.txt", true},
        "ordinary property rename Undo must restore the source");
    require(property_value(*properties, "fm.property.name") == "root.txt" && (*preview_name).text.read() == "root.txt",
        "property rename Undo must refresh both inspector names");

    // Construction at actual Home observes authority only; all mutations above
    // remain inside generated fixture data. Windows Home is a known-folder API.
    const std::filesystem::path home = file_manager::user_home_directory();
    const std::shared_ptr<file_manager::Application> home_application =
        std::make_shared<file_manager::Application>(home, std::nullopt,
            file_manager::OperationPolicy::ordinary_local, std::string{});
    ApplicationStopGuard home_guard{*home_application};
    require(file_manager::ApplicationInteractionProbe::local_actions_available(*home_application),
        "ordinary construction at Home must admit local actions without a root grant");
    const std::shared_ptr<file_manager::Application> readonly_application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt,
            file_manager::OperationPolicy::read_only, std::string{});
    ApplicationStopGuard readonly_guard{*readonly_application};
    require(!file_manager::ApplicationInteractionProbe::local_actions_available(*readonly_application),
        "explicit read-only construction must not admit local actions");
}

struct OrdinaryWorkerGate final {
    std::atomic<bool> entered{};
    std::atomic<bool> released{};
    void wait() {
        entered.store(true);
        while (!released.load()) std::this_thread::sleep_for(1ms);
    }
    bool ready() const {
        const bool value = entered.load();
        return value;
    }
};

struct ReleaseOrdinaryWorker final {
    std::shared_ptr<OrdinaryWorkerGate> gate{};
    ~ReleaseOrdinaryWorker() { (*gate).released.store(true); }
};

void test_preview_work_follows_visible_demand() {
    TemporaryTree fixture{};
    const std::filesystem::path source = std::filesystem::path(__FILE__).parent_path().parent_path() /
        "ui/boards/file_manager/assets/house/view@2x.png";
    const std::filesystem::path image_path = fixture.root() / "preview.png";
    const bool copied = std::filesystem::copy_file(source, image_path);
    require(copied, "preview demand fixture must contain a decodable PNG");
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt, false, std::string{});
    ApplicationStopGuard stop_guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects = std::dynamic_pointer_cast<gui_forms::ObjectView>(
        (*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::PictureBox> picture = std::dynamic_pointer_cast<gui_forms::PictureBox>(
        (*window).find("fm.inspector.preview.image"));
    const std::shared_ptr<gui_forms::Label> text = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("fm.inspector.preview.text"));
    constexpr std::string_view toggle_id = "file-manager-app.shell.workspace.selection.inspector.facts.preview.toggle";
    const gui_forms::Control::Ptr surface = (*window).find(
        "file-manager-app.shell.workspace.selection.inspector.facts.preview.surface");
    require(objects && picture && text && surface, "preview demand controls must exist");
    require_eventually(*application, ObjectNamed{*objects, "preview.png"}, "preview demand fixture must enumerate");
    const std::string text_id = object_id(*objects, "root.txt");
    const std::string image_id = object_id(*objects, "preview.png");

    // Freeze the sole ordinary worker after startup. Queue deltas now identify
    // scheduling directly, without sleeps or filesystem timing assumptions.
    // The gate owner outlives the callback; release precedes stop on every exit.
    const std::shared_ptr<OrdinaryWorkerGate> gate = std::make_shared<OrdinaryWorkerGate>();
    const ReleaseOrdinaryWorker release{gate};
    file_manager::ApplicationInteractionProbe::post_worker(*application,
        std::bind_front(&OrdinaryWorkerGate::wait, gate));
    require_eventually(*application, std::bind_front(&OrdinaryWorkerGate::ready, gate),
        "ordinary worker must reach the preview test gate");
    require(file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 0U,
        "startup work must drain before preview scheduling is observed");
    (*window).resize({1340.0, 500.0});
    (*window).perform_layout();
    bool selected = (*window).perform_semantic_action(text_id, gui_forms::SemanticAction::select);
    require(selected && !(*surface).effectively_visible(), "short viewport must start with collapsed preview");
    selected = (*window).perform_semantic_action(image_id, gui_forms::SemanticAction::select);
    require(selected && file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 0U,
        "changing hidden selections must schedule no file read or decode work");

    (*window).resize({1340.0, 850.0});
    (*window).perform_layout();
    const std::uint64_t obsolete_generation = file_manager::ApplicationInteractionProbe::preview_generation(*application);
    require((*surface).effectively_visible() &&
        file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 1U,
        "automatic expansion must request only the latest selection once");
    const file_manager::ObjectIdentity image_identity = file_manager::observe_identity(image_path);
    const file_manager::PreviewResult obsolete_result = file_manager::load_preview(fixture.root(), image_path, image_identity);
    require(obsolete_result.kind == file_manager::PreviewKind::png, "obsolete completion fixture must own valid PNG bytes");
    (*window).resize({1340.0, 500.0});
    (*window).perform_layout();
    require(file_manager::ApplicationInteractionProbe::preview_generation(*application) != obsolete_generation,
        "automatic collapse must cancel an already queued preview generation");
    file_manager::ApplicationInteractionProbe::deliver_preview(*application, obsolete_result, image_id, obsolete_generation);
    require(!(*picture).visible.read() && !(*text).visible.read(), "late hidden completion must not publish a preview");
    (*window).resize({1340.0, 850.0});
    (*window).perform_layout();
    require(file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 2U,
        "reopening a cancelled request must schedule one fresh generation");
    file_manager::ApplicationInteractionProbe::deliver_preview(*application, obsolete_result, image_id, obsolete_generation);
    require(!(*picture).visible.read() && !(*text).visible.read(), "old completion must remain obsolete after reopening the same file");

    const std::shared_ptr<gui_forms::Command> pane =
        file_manager::ApplicationInteractionProbe::command(*application, "view.selection-pane");
    const std::shared_ptr<gui_forms::Command> settings =
        file_manager::ApplicationInteractionProbe::command(*application, "file.settings");
    require(pane && settings, "pane and Settings commands must exist");
    bool invoked = (*pane).execute("fixture.preview.hide-pane");
    require(invoked && !(*surface).effectively_visible(), "whole-pane collapse must retire visible preview demand");
    selected = (*window).perform_semantic_action(text_id, gui_forms::SemanticAction::select);
    require(selected && file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 2U,
        "selection with a collapsed inspector must not queue preview work");
    invoked = (*pane).execute("fixture.preview.restore-pane");
    require(invoked && file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 3U,
        "restoring the inspector must request its current selection once");

    // Supply an explicit settings fixture before opening the page, so no
    // service request shares the queue being measured. Enabling while hidden
    // must retain intent without scheduling; disabling must revoke that intent.
    invoked = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(invoked && !(*surface).effectively_visible(), "preview toggle must cancel pending demand");
    fileman::orchestrator::SettingsSchemaInfo schema{};
    schema.schema_revision = "preview-demand-fixture";
    fileman::orchestrator::SettingsSnapshotInfo snapshot{};
    snapshot.schema_revision = schema.schema_revision;
    snapshot.revision = 1U;
    snapshot.recovery_provenance = "fixture";
    snapshot.values = {{"previews.builtin_enabled", false}};
    file_manager::ApplicationInteractionProbe::install_settings_state(*application, schema, snapshot);
    invoked = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(invoked && (*surface).effectively_visible() &&
        file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 3U,
        "reopening must not revive a preview disabled by settings");
    invoked = (*settings).execute("fixture.preview.settings");
    require(invoked && !(*surface).effectively_visible(), "Settings must hide the preview ancestry");
    snapshot.values = {{"previews.builtin_enabled", true}};
    file_manager::ApplicationInteractionProbe::install_settings_state(*application, schema, snapshot);
    require(file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 3U,
        "enabling previews while Settings hides the workspace must defer file work");
    invoked = (*settings).execute("fixture.preview.files");
    require(invoked && (*surface).effectively_visible() &&
        file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 4U,
        "returning from Settings must resume one current preview request");
    const std::uint64_t before_settings = file_manager::ApplicationInteractionProbe::preview_generation(*application);
    invoked = (*settings).execute("fixture.preview.settings-again");
    require(invoked && file_manager::ApplicationInteractionProbe::preview_generation(*application) != before_settings,
        "entering Settings must cancel an outstanding request even when the preview itself stays expanded");
    invoked = (*settings).execute("fixture.preview.files-again");
    require(invoked && file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 5U,
        "returning again must replace the cancelled request exactly once");

    const std::uint64_t before_multi = file_manager::ApplicationInteractionProbe::preview_generation(*application);
    (*objects).set_selected_ids({text_id, image_id}, text_id);
    require(file_manager::ApplicationInteractionProbe::preview_generation(*application) != before_multi &&
        file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 5U,
        "multiple selection must cancel a single-file request without replacing it");
    (*objects).clear_selection();
    require(file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 5U,
        "clearing selection must not revive deferred file work");
    selected = (*window).perform_semantic_action(image_id, gui_forms::SemanticAction::select);
    require(selected && file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 6U,
        "a new visible selection must schedule one preview after selection reset");

    // Retained layout collapse has its own availability signal; it does not
    // change the authored visible bit or emit Control::visible_changed().
    const std::shared_ptr<gui_forms::ResponsiveTrackPanel> shell =
        std::dynamic_pointer_cast<gui_forms::ResponsiveTrackPanel>((*window).find("file-manager-app.shell"));
    const gui_forms::Control::Ptr workspace = (*window).find("file-manager-app.shell.workspace");
    require(shell && workspace, "preview layout fixture must have an authored workspace track");
    const stxlib::Optional<std::uint32_t> workspace_track = (*shell).child_track[*workspace].read();
    require(workspace_track.present(), "workspace must occupy a named shell track");
    const gui_forms::ResponsiveTrackSpec original_track = (*shell).track_specs()[*workspace_track.value()];
    gui_forms::ResponsiveTrackSpec hidden_track = original_track;
    hidden_track.hidden = true;
    const std::uint64_t before_layout = file_manager::ApplicationInteractionProbe::preview_generation(*application);
    (*shell).set_track_spec(*workspace_track.value(), hidden_track);
    (*window).perform_layout();
    require((*workspace).visible.read() && (*workspace).layout_collapsed() && !(*surface).effectively_visible(),
        "layout-only collapse must preserve authored visibility while hiding the preview");
    require(file_manager::ApplicationInteractionProbe::preview_generation(*application) != before_layout,
        "layout-only collapse must cancel pending preview demand");
    (*shell).set_track_spec(*workspace_track.value(), original_track);
    (*window).perform_layout();
    require((*surface).effectively_visible() &&
        file_manager::ApplicationInteractionProbe::pending_worker_count(*application) == 7U,
        "restoring a layout-collapsed track must resume one preview request");
    (*gate).released.store(true);
    require_eventually(*application, ImagePreviewReady{*picture}, "only the final requested PNG must reach the preview");
    require((*picture).effectively_visible() && !(*text).visible.read(), "final preview must be visible without obsolete text");
    const gui_forms::ImageId retained_image = (*picture).image.read();
    const std::uint64_t completed_generation = file_manager::ApplicationInteractionProbe::preview_generation(*application);
    invoked = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(invoked && !(*picture).effectively_visible(), "completed preview must collapse");
    invoked = (*window).perform_semantic_action(toggle_id, gui_forms::SemanticAction::press);
    require(invoked && (*picture).effectively_visible() && (*picture).image.read() == retained_image &&
        file_manager::ApplicationInteractionProbe::preview_generation(*application) == completed_generation,
        "reopening a completed preview must reuse its registered image without a new read or decode");
}

[[nodiscard]] gui_forms::HostCapabilities path_clipboard_capabilities() {
    gui_forms::HostCapabilities capabilities{};
    capabilities.platform = "file-manager-clipboard-fixture";
    capabilities.available = gui_forms::HostCapability::clipboard;
    return capabilities;
}

class PathClipboard final : public gui_forms::HostServices {
public:
    PathClipboard() : HostServices(path_clipboard_capabilities()) {}
    ~PathClipboard() override { shutdown(); }
    std::string text{"untouched clipboard"};
    std::size_t writes{};
    bool refuse{};
protected:
    [[nodiscard]] gui_forms::HostMonitorResult query_monitors_impl() override { return {}; }
    [[nodiscard]] gui_forms::HostServiceStatus set_cursor_impl(gui_forms::CursorKind) override { return {}; }
    [[nodiscard]] gui_forms::HostServiceStatus set_pointer_capture_impl(bool, std::uint64_t) override { return {}; }
    [[nodiscard]] gui_forms::HostClipboardTextResult read_clipboard_text_impl() override { return {}; }
    [[nodiscard]] gui_forms::HostServiceStatus write_clipboard_text_impl(const std::string_view value) override {
        ++writes;
        if (refuse) return {gui_forms::HostServiceError::backend_failure};
        text.assign(value);
        return {};
    }
    [[nodiscard]] gui_forms::HostDialogResult show_dialog_impl(const gui_forms::HostDialogRequest&) override { return {}; }
    [[nodiscard]] gui_forms::HostServiceStatus play_sound_cue_impl(const gui_forms::HostSoundCueRequest&) override { return {}; }
};

void test_copy_path_uses_complete_selection() {
    TemporaryTree fixture{};
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt,
            file_manager::OperationPolicy::read_only, std::string{});
    ApplicationStopGuard guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects =
        std::dynamic_pointer_cast<gui_forms::ObjectView>((*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::Label> status = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.ready"));
    const std::shared_ptr<gui_forms::Command> copy =
        file_manager::ApplicationInteractionProbe::command(*application, "commands.copy-path");
    require(objects && status && copy, "Copy path fixture needs the actual command and object view");
    require_eventually(*application, ObjectNamed{*objects, "root.txt"}, "Copy path fixture must enumerate");
    PathClipboard clipboard{};
    // The session observes both owners and detaches before either is destroyed.
    gui_forms::HostSession session(*window, path_clipboard_capabilities(), &clipboard);
    const std::string file = object_id(*objects, "root.txt");
    const std::string folder = object_id(*objects, "Documents");
    (*objects).clear_selection();
    bool invoked = (*copy).execute("fixture.copy-path.empty");
    require(invoked && clipboard.text == file_manager::path_utf8(fixture.root()),
        "no selection must copy the browsing folder");
    (*objects).selected_id = file;
    invoked = (*copy).execute("fixture.copy-path.single");
    require(invoked && clipboard.text == file_manager::path_utf8(fixture.root() / "root.txt") &&
        (*status).text.read() == "Path copied", "one selection must copy its exact path");
    (*objects).set_selected_ids({file, folder});
    invoked = (*copy).execute("fixture.copy-path.multiple");
    const std::string expected = file_manager::path_utf8(fixture.root() / "Documents") + "\n" +
        file_manager::path_utf8(fixture.root() / "root.txt");
    require(invoked && clipboard.text == expected && (*status).text.read() == "Paths copied" &&
        clipboard.writes == 3U, "multiple selection must publish every selected path in one clipboard write");
    clipboard.refuse = true;
    invoked = (*copy).execute("fixture.copy-path.refused");
    require(invoked && (*status).text.read() == "Clipboard unavailable" && clipboard.text == expected,
        "a refused host write must not report success");
    file_manager::ApplicationInteractionProbe::forget_entry(*application, folder);
    invoked = (*copy).execute("fixture.copy-path.missing");
    require(invoked && (*status).text.read() == "Paths not copied" && clipboard.text == expected &&
        clipboard.writes == 4U, "a missing selected binding must not publish a partial list or the current folder");
}

void test_path_text_encoding_and_bounds() {
    std::unordered_map<std::string, file_manager::DirectoryEntry> entries{};
    file_manager::DirectoryEntry first{};
    first.path = std::filesystem::path(u8"folder with spaces/\u03a9-\U0001f4c4.txt");
    file_manager::DirectoryEntry second{};
    second.path = std::filesystem::path(u8"another/quoted'\nname.txt");
    entries.emplace("first", first);
    entries.emplace("second", second);
    const std::array<std::string, 2> selected{"second", "first"};
    const std::string expected = file_manager::path_utf8(second.path) + "\n" + file_manager::path_utf8(first.path);
    const file_manager::detail::PathText exact = file_manager::detail::selected_path_text(
        entries, selected, {}, expected.size());
    require(exact.status == file_manager::detail::PathTextStatus::ready && exact.text == expected,
        "path text must preserve requested order, Unicode, spaces, apostrophes and embedded newlines");
    const file_manager::detail::PathText too_large = file_manager::detail::selected_path_text(
        entries, selected, {}, expected.size() - 1U);
    require(too_large.status == file_manager::detail::PathTextStatus::too_large && too_large.text.empty(),
        "one byte over the publication limit must return no partial text");
    entries.erase("first");
    const file_manager::detail::PathText missing = file_manager::detail::selected_path_text(
        entries, selected, {}, expected.size());
    require(missing.status == file_manager::detail::PathTextStatus::missing_entry && missing.text.empty(),
        "a missing selected path must not fall back to current location");
#if defined(_WIN32)
    const std::wstring invalid_native(1U, static_cast<wchar_t>(0xd800U));
    first.path = std::filesystem::path(invalid_native);
    entries.emplace("first", first);
    const file_manager::detail::PathText invalid = file_manager::detail::selected_path_text(
        entries, selected, {}, 1024U);
    require(invalid.status == file_manager::detail::PathTextStatus::invalid_encoding && invalid.text.empty(),
        "unpaired Windows surrogates must fail without replacement characters or partial publication");
#endif
}

void test_multi_selection_reports_observed_facts() {
    TemporaryTree fixture{};
    const std::filesystem::path second_path = fixture.root() / "second.txt";
    std::ofstream second_file(second_path, std::ios::binary);
    second_file << "abc";
    second_file.close();
    require(second_file.good(), "selection fixture must finish its second file");
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(fixture.root(), std::nullopt,
            file_manager::OperationPolicy::read_only, std::string{});
    ApplicationStopGuard guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects = std::dynamic_pointer_cast<gui_forms::ObjectView>(
        (*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::PropertyList> properties = std::dynamic_pointer_cast<gui_forms::PropertyList>(
        (*window).find("fm.selection.properties"));
    const std::shared_ptr<gui_forms::Label> caption = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.workspace.selection.inspector.facts.preview.kind"));
    require(objects && properties && caption, "selection fixture needs the actual inspector");
    struct SelectionFilesReady final {
        const gui_forms::ObjectView& objects;
        bool operator()() const {
            const bool ready = has_object_named(objects, "second.txt");
            return ready;
        }
    };
    require_eventually(*application, SelectionFilesReady{*objects},
        "selection fixture must load both files");
    const std::string first = object_id(*objects, "root.txt");
    const std::string second = object_id(*objects, "second.txt");
    const std::string folder = object_id(*objects, "Documents");
    const std::string other_folder = object_id(*objects, "Pictures");
    (*objects).selected_id = first;
    const std::shared_ptr<gui_forms::TextBox> location = std::dynamic_pointer_cast<gui_forms::TextBox>(
        (*properties).editor("fm.property.location"));
    require(location && (*location).read_only.read(), "inspector location must expose selectable read-only text");
    const std::string first_path = file_manager::path_utf8(fixture.root() / "root.txt");
    require((*location).text.read() == first_path, "inspector location must preserve the full selected path");
    const bool revealed = (*window).perform_semantic_action(
        "file-manager-app.shell.commands.arrange-group.actions.settings", gui_forms::SemanticAction::press);
    require(revealed, "location fixture must reveal the ordinary inspector");
    (*window).perform_layout();
    const bool focused = (*window).request_focus(location);
    require(focused, "inspector location must accept focus for text navigation and copying");
    PathClipboard clipboard{};
    // The host session detaches before the clipboard and window owners end.
    gui_forms::HostSession session(*window, path_clipboard_capabilities(), &clipboard);
#if defined(__APPLE__)
    constexpr gui_forms::Modifier primary = gui_forms::Modifier::meta;
#else
    constexpr gui_forms::Modifier primary = gui_forms::Modifier::control;
#endif
    const bool selected_text = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::a, primary});
    const bool copied = (*window).dispatch_key(
        {gui_forms::KeyAction::down, gui_forms::PhysicalKey::c, primary});
    require(selected_text && copied && clipboard.text == first_path && (*objects).selected_ids().size() == 1U,
        "location Select All and Copy must use the entire path without selecting other files");
    static_cast<void>((*window).dispatch_text({"replacement"}));
    static_cast<void>((*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::backspace}));
    static_cast<void>((*window).dispatch_key({gui_forms::KeyAction::down, gui_forms::PhysicalKey::delete_forward}));
    require((*location).text.read() == first_path && property_value(*properties, "fm.property.location") == first_path,
        "typing and deletion must not alter the observed location");
    (*objects).set_selected_ids({first, second});
    require((*location).text.read() == file_manager::path_utf8(fixture.root()) && (*location).selected_text().empty(),
        "multiple selection must replace the location and retire the previous text selection");
    const std::uintmax_t bytes = std::filesystem::file_size(fixture.root() / "root.txt") +
        std::filesystem::file_size(second_path);
    const std::string expected_size = file_manager::format_bytes(bytes) + " in files";
    require((*caption).text.read() == "2 files" && property_value(*properties, "fm.property.kind") == "Document" &&
        property_value(*properties, "fm.property.name") == "2 selected objects" &&
        property_value(*properties, "fm.property.size") == expected_size,
        "multi-selection must replace old single-file facts with common type and observed total");
    const gui_forms::Control::Ptr name_editor = (*properties).editor("fm.property.name");
    require(name_editor && !(*name_editor).enabled.read(), "aggregate facts must not enable batch rename");

    (*objects).set_selected_ids({first, folder});
    const std::optional<std::string> mixed_size = property_value(*properties, "fm.property.size");
    require((*caption).text.read() == "1 file · 1 folder" &&
        property_value(*properties, "fm.property.kind") == "Multiple kinds" &&
        mixed_size && (*mixed_size).find("Folder contents not counted") != std::string::npos,
        "mixed file/folder selection must name the excluded recursive contents");
    (*objects).set_selected_ids({folder, other_folder});
    require((*caption).text.read() == "2 folders" && property_value(*properties, "fm.property.kind") == "Folder" &&
        property_value(*properties, "fm.property.size") == "Folder contents not counted",
        "folder-only selection must show a shared type without a fabricated zero-byte size");
    (*objects).selected_id = first;
    require(property_value(*properties, "fm.property.name") == "root.txt" &&
        property_value(*properties, "fm.property.kind") == "Document",
        "returning to one file must retire aggregate property values");
    (*objects).clear_selection();
    require((*location).text.read() == "—" && (*location).selected_text().empty(),
        "clearing selection must retire the old location text");
    require(property_value(*properties, "fm.property.name") == "—" &&
        property_value(*properties, "fm.property.size") == "—",
        "clearing selection must retire aggregate facts");
}

void test_ordinary_queued_parent_identity() {
    TemporaryTree fixture{};
    const std::filesystem::path parent = fixture.root() / "Documents";
    const std::filesystem::path held = fixture.root() / "Pictures" / "Held";
    const std::filesystem::path replacement_folder = parent / "New folder";
    const std::filesystem::path held_folder = held / "New folder";
    const std::shared_ptr<file_manager::Application> application =
        std::make_shared<file_manager::Application>(parent, std::nullopt,
            file_manager::OperationPolicy::ordinary_local, std::string{});
    ApplicationStopGuard guard{*application};
    const std::unique_ptr<gui_forms::Window> window = (*application).make_window();
    (*application).bind_host(host_noop, host_noop);
    const std::shared_ptr<gui_forms::ObjectView> objects = std::dynamic_pointer_cast<gui_forms::ObjectView>(
        (*window).find("fm.objects.current-folder"));
    const std::shared_ptr<gui_forms::Label> status = std::dynamic_pointer_cast<gui_forms::Label>(
        (*window).find("file-manager-app.shell.status.ready"));
    require(objects && status, "queued ordinary fixture controls must exist");
    require_eventually(*application, ObjectNamed{*objects, "inside.txt"},
        "queued ordinary fixture must enumerate");
    const std::shared_ptr<OrdinaryWorkerGate> gate = std::make_shared<OrdinaryWorkerGate>();
    const ReleaseOrdinaryWorker release{gate};
    // Both callbacks retain the gate. The release guard runs before application
    // shutdown even when an assertion throws, so the operation worker can drain.
    file_manager::ApplicationInteractionProbe::post_operation(*application,
        std::bind_front(&OrdinaryWorkerGate::wait, gate));
    require_eventually(*application, std::bind_front(&OrdinaryWorkerGate::ready, gate),
        "application operation worker must reach the test gate");
    const std::shared_ptr<gui_forms::Command> create =
        file_manager::ApplicationInteractionProbe::command(*application, "file.new-folder");
    require(create != nullptr, "queued ordinary New Folder command must exist");
    const bool requested = (*create).execute("fixture.ordinary.queued-parent");
    require(requested, "ordinary command must be requested before parent replacement");
    std::filesystem::rename(parent, held);
    std::filesystem::create_directory(parent);
    (*gate).released.store(true);
    struct ParentRefused final {
        const gui_forms::Label& status;
        bool operator()() const {
            const bool refused = status.text.read() == "Operation refused · parent_identity_changed";
            return refused;
        }
    };
    require_eventually(*application, ParentRefused{*status},
        "queued ordinary action must reject the request-time parent replacement");
    require(!std::filesystem::exists(replacement_folder) && !std::filesystem::exists(held_folder),
        "queued refusal must not create in either the replacement or moved parent");
}

} // namespace

int main() {
    try {
        test_copy_path_uses_complete_selection();
        test_path_text_encoding_and_bounds();
        test_multi_selection_reports_observed_facts();
        test_ordinary_local_actions_outside_launch_root();
        test_ordinary_queued_parent_identity();
        test_stop_during_ui_drain_revokes_remaining_callbacks();
        test_application_controls_navigate_real_directories();
        test_details_headers_sort_without_opening_objects();
        test_search_supersession_retires_replies_and_shutdown();
        test_search_preparation_owns_observations_and_cancellation();
        test_search_match_claims_remain_bounded();
        test_search_source_records_follow_displayed_rows();
        test_search_coverage_survives_paging_and_resets_on_replacement();
        test_selected_file_previews_reach_visible_layout();
        test_preview_work_follows_visible_demand();
        test_application_command_surfaces_and_house_mark();
        test_application_command_truth_across_files_search_and_settings();
        test_criteria_virtual_folder_is_retained_exact_and_catalogue_only();
        test_settings_tabs_and_transaction_actions_are_truthful();
        test_rename_initial_selection_and_unchanged_name();
        test_property_name_rename_is_protected_and_collision_safe();
        test_adaptive_layout_preserves_fields_commands_and_selection();
        test_installed_criteria_route_when_requested();
        test_installed_daily_navigation_when_requested();
        std::cout << "file manager application interaction tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "file manager application interaction tests failed: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
