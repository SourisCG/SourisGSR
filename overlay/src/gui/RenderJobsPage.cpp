#include "../../include/gui/RenderJobsPage.hpp"
#include "../../include/gui/CustomRendererWidget.hpp"
#include "../../include/gui/VideoEncodingOptions.hpp"
#include "../../include/gui/ScrollablePage.hpp"
#include "../../include/gui/LineSeparator.hpp"
#include "../../include/gui/GsrPage.hpp"
#include "../../include/gui/PageStack.hpp"
#include "../../include/gui/Button.hpp"
#include "../../include/gui/Label.hpp"
#include "../../include/gui/List.hpp"
#include "../../include/gui/Utils.hpp"
#include "../../include/VideoEditorJobs.hpp"
#include "../../include/Utils.hpp"
#include "../../include/Theme.hpp"
#include "../../include/Translation.hpp"

#include <mglpp/graphics/Texture.hpp>
#include <mglpp/window/Window.hpp>

namespace gsr {
    static const float content_spacing_scale = 0.012f;
    static const float row_spacing_scale = 0.015f;
    static const float title_spacing_scale = 0.01f;
    static const float details_spacing_scale = 0.002f;
    static const float thumbnail_width_scale = 0.25f;
    static const float progress_bar_height_scale = 0.008f;
    static const size_t max_filename_length = 100;
    static const mgl::Color thumbnail_background_color(0, 0, 0, 200);
    static const mgl::Color progress_background_color(0, 0, 0, 120);
    static const mgl::Color button_background_color(0, 0, 0, 120);

    static std::unique_ptr<Label> create_label(const char *font_desc, const std::string &text, float width) {
        auto label = std::make_unique<Label>(font_desc, text.c_str(), get_color_theme().text_color);
        label->set_wrap_width((int)width);
        label->set_max_rows(1);
        return label;
    }

    static std::string get_video_description(const VideoEditorOptions &options) {
        const VideoEditorVideo &video = options.video;
        if(!video.codec && !video.target_size_mib && !video.resolution)
            return options.precise ? TR("Video: precise cutting") : TR("Video: fast cutting");

        std::string description = TR("Video: re-encoding");
        if(video.codec)
            description += std::string(", ") + get_video_codec_name(*video.codec);
        if(video.target_size_mib)
            description += ", " + format_mebibytes(*video.target_size_mib, 2);
        if(video.resolution)
            description += ", " + std::to_string(video.resolution->x) + "x" + std::to_string(video.resolution->y);
        return description;
    }

    static std::optional<std::string> get_audio_description(const VideoEditorOptions &options) {
        if(!options.audio)
            return std::nullopt;

        const int num_tracks = (int)options.audio->streams.size();
        std::string description = options.audio->merge && num_tracks > 1 ? TRF("Audio tracks: %d (merged)", num_tracks) : TRF("Audio tracks: %d", num_tracks);
        if(options.audio_codec && num_tracks > 0)
            description += std::string(", ") + get_audio_codec_name(*options.audio_codec);
        return description;
    }

    static std::string get_output_size_text(int64_t output_size_bytes) {
        return TRF("File size: %s", format_mebibytes(output_size_bytes / (1024.0 * 1024.0), 2).c_str());
    }

    RenderJobsPage::RenderJobsPage(PageStack *page_stack, VideoEditorJobs *editor_jobs, std::string thumbnailer_program_path) :
        StaticPage(mgl::vec2f(get_theme().window_width, get_theme().window_height).floor()),
        editor_jobs(editor_jobs),
        thumbnails(std::move(thumbnailer_program_path))
    {
        auto content_page = std::make_unique<GsrPage>(TR("Video editor"), "");
        content_page->set_icon(&get_theme().video_editor_texture);
        content_page->add_button(TR("Back"), "back", get_color_theme().page_bg_color);
        content_page->add_button(TR("Cancel all"), "cancel_all", get_color_theme().page_bg_color);
        content_page->on_click = [this, page_stack](const std::string &id) {
            if(id == "back")
                page_stack->pop();
            else if(id == "cancel_all")
                this->editor_jobs->cancel_all();
        };
        content_page->add_widget(create_content(content_page->get_inner_size()));
        content_page_ptr = content_page.get();
        add_widget(std::move(content_page));

        load_jobs();
    }

    void RenderJobsPage::draw(mgl::Window &window, mgl::vec2f offset) {
        if(editor_jobs->get_active_jobs_change_counter() != loaded_jobs_change_counter)
            load_jobs();

        update_progress_labels();
        thumbnails.update();
        StaticPage::draw(window, offset);
    }

    std::unique_ptr<Widget> RenderJobsPage::create_content(mgl::vec2f size) {
        auto scrollable_page = std::make_unique<ScrollablePage>(size);

        auto no_jobs_label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), TR("No active render jobs"), get_color_theme().text_color);
        no_jobs_label_ptr = no_jobs_label.get();

        auto jobs_list = std::make_unique<List>(List::Orientation::VERTICAL);
        jobs_list->set_spacing(row_spacing_scale);
        jobs_list_ptr = jobs_list.get();

        auto content_list = std::make_unique<List>(List::Orientation::VERTICAL);
        content_list->set_spacing(content_spacing_scale);
        content_list->add_widget(std::make_unique<Label>(get_theme().title_font_desc.c_str(), TR("Render jobs"), get_color_theme().text_color));
        content_list->add_widget(std::move(no_jobs_label));
        content_list->add_widget(std::move(jobs_list));

        scrollable_page_ptr = scrollable_page.get();
        scrollable_page->add_widget(std::move(content_list));
        return scrollable_page;
    }

    std::unique_ptr<List> RenderJobsPage::create_job_row(const VideoEditorJobInfo &job, float width) {
        const mgl::vec2f thumbnail_size = mgl::vec2f(width * thumbnail_width_scale, width * thumbnail_width_scale * thumbnail_height_to_width_ratio).floor();

        auto cancel_button = std::make_unique<Button>(get_theme().body_font_desc.c_str(), TR("Cancel"), mgl::vec2f(0.0f, 0.0f), button_background_color);
        cancel_button->on_click = [this, job_id = job.id]() {
            editor_jobs->cancel(job_id);
        };

        auto row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        const float info_width = width - thumbnail_size.x - cancel_button->get_size().x - row->get_spacing() * 2.0f;
        row->add_widget(create_thumbnail(job.input_filepath, thumbnail_size));
        row->add_widget(create_job_info(job, info_width));
        row->add_widget(std::move(cancel_button));
        return row;
    }

    std::unique_ptr<CustomRendererWidget> RenderJobsPage::create_thumbnail(const std::string &video_filepath, mgl::vec2f size) {
        auto thumbnail = std::make_unique<CustomRendererWidget>(size);
        thumbnail->draw_handler = [this, video_filepath](mgl::Window &window, mgl::vec2f pos, mgl::vec2f size) {
            draw_rectangle(window, pos, size, thumbnail_background_color);
            mgl::Texture *texture = thumbnails.get_thumbnail(video_filepath);
            if(texture)
                draw_texture_fit(window, texture, pos, size);
        };
        return thumbnail;
    }

    std::unique_ptr<List> RenderJobsPage::create_job_info(const VideoEditorJobInfo &job, float width) {
        const char *body_font = get_theme().body_font_desc.c_str();
        const std::string output_filename = truncate_utf8(filepath_get_filename(job.output_filepath.c_str()), max_filename_length);
        const std::string input_filename = filepath_get_filename(job.input_filepath.c_str());

        auto details = std::make_unique<List>(List::Orientation::VERTICAL);
        details->set_spacing(details_spacing_scale);
        details->add_widget(create_label(body_font, TRF("Source video: %s", input_filename.c_str()), width));
        if(job.duration_seconds)
            details->add_widget(create_label(body_font, TRF("Duration: %s", format_duration(*job.duration_seconds).c_str()), width));
        details->add_widget(create_label(body_font, get_video_description(job.options), width));
        if(const std::optional<std::string> audio_description = get_audio_description(job.options))
            details->add_widget(create_label(body_font, *audio_description, width));

        auto size_label = create_label(body_font, get_output_size_text(editor_jobs->get_progress(job.id).output_size_bytes), width);
        Label *size_label_ptr = size_label.get();
        details->add_widget(std::move(size_label));
        details->add_widget(create_progress_row(job.id, size_label_ptr, width));

        auto info = std::make_unique<List>(List::Orientation::VERTICAL);
        info->set_spacing(title_spacing_scale);
        info->add_widget(create_label(get_theme().title_font_desc.c_str(), output_filename, width));
        info->add_widget(std::move(details));
        return info;
    }

    std::unique_ptr<List> RenderJobsPage::create_progress_row(uint64_t job_id, Label *size_label, float width) {
        auto row = std::make_unique<List>(List::Orientation::HORIZONTAL, List::Alignment::CENTER);
        auto label = std::make_unique<Label>(get_theme().body_font_desc.c_str(), "100%", get_color_theme().text_color);
        const float bar_width = width - label->get_size().x - row->get_spacing();
        job_progresses.push_back({job_id, label.get(), size_label});

        auto bar = std::make_unique<CustomRendererWidget>(mgl::vec2f(bar_width, progress_bar_height_scale * get_theme().window_height).floor());
        bar->draw_handler = [this, job_id](mgl::Window &window, mgl::vec2f pos, mgl::vec2f size) {
            const float fraction = editor_jobs->get_progress(job_id).percentage / 100.0f;
            draw_rectangle(window, pos, size, progress_background_color);
            draw_rectangle(window, pos, mgl::vec2f(size.x * fraction, size.y).floor(), get_color_theme().tint_color);
        };

        row->add_widget(std::move(bar));
        row->add_widget(std::move(label));
        return row;
    }

    void RenderJobsPage::load_jobs() {
        loaded_jobs_change_counter = editor_jobs->get_active_jobs_change_counter();
        const std::vector<VideoEditorJobInfo> jobs = editor_jobs->get_active_jobs();

        job_progresses.clear();
        jobs_list_ptr->clear();
        const float width = scrollable_page_ptr->get_inner_size().x;
        std::vector<std::string> input_filepaths;
        for(size_t i = 0; i < jobs.size(); ++i) {
            if(i > 0)
                jobs_list_ptr->add_widget(std::make_unique<LineSeparator>(LineSeparator::Orientation::HORIZONTAL, width));
            jobs_list_ptr->add_widget(create_job_row(jobs[i], width));
            input_filepaths.push_back(jobs[i].input_filepath);
        }
        thumbnails.set_wanted_thumbnails(input_filepaths);

        no_jobs_label_ptr->set_visible(jobs.empty());
        content_page_ptr->set_button_visible("cancel_all", !jobs.empty());
    }

    void RenderJobsPage::update_progress_labels() {
        for(JobProgress &job_progress : job_progresses) {
            const VideoEditorJobProgress progress = editor_jobs->get_progress(job_progress.job_id);
            if(progress.percentage != job_progress.shown.percentage)
                job_progress.percentage_label->set_text(std::to_string(progress.percentage) + "%");

            if(progress.output_size_bytes != job_progress.shown.output_size_bytes)
                job_progress.size_label->set_text(get_output_size_text(progress.output_size_bytes));

            job_progress.shown = progress;
        }
    }
}
