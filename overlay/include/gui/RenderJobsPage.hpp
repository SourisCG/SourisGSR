#pragma once

#include "StaticPage.hpp"
#include "../VideoEditorJobs.hpp"
#include "../VideoThumbnails.hpp"

#include <stdint.h>
#include <vector>

namespace gsr {
    class PageStack;
    class GsrPage;
    class ScrollablePage;
    class CustomRendererWidget;
    class List;
    class Label;

    class RenderJobsPage : public StaticPage {
    public:
        RenderJobsPage(PageStack *page_stack, VideoEditorJobs *editor_jobs, std::string thumbnailer_program_path);
        RenderJobsPage(const RenderJobsPage&) = delete;
        RenderJobsPage& operator=(const RenderJobsPage&) = delete;

        void draw(mgl::Window &window, mgl::vec2f offset) override;
    private:
        struct JobProgress {
            uint64_t job_id = 0;
            Label *percentage_label = nullptr;
            Label *size_label = nullptr;
            VideoEditorJobProgress shown = { -1, -1 };
        };

        std::unique_ptr<Widget> create_content(mgl::vec2f size);
        std::unique_ptr<List> create_job_row(const VideoEditorJobInfo &job, float width);
        std::unique_ptr<CustomRendererWidget> create_thumbnail(const std::string &video_filepath, mgl::vec2f size);
        std::unique_ptr<List> create_job_info(const VideoEditorJobInfo &job, float width);
        std::unique_ptr<List> create_progress_row(uint64_t job_id, Label *size_label, float width);
        void load_jobs();
        void update_progress_labels();
    private:
        VideoEditorJobs *editor_jobs = nullptr;
        VideoThumbnails thumbnails;
        uint64_t loaded_jobs_change_counter = 0;
        std::vector<JobProgress> job_progresses;
        GsrPage *content_page_ptr = nullptr;
        ScrollablePage *scrollable_page_ptr = nullptr;
        List *jobs_list_ptr = nullptr;
        Label *no_jobs_label_ptr = nullptr;
    };
}
