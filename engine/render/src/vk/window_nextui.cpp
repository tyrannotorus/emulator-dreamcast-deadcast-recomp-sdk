// See window.h. The Window of a NextUI handheld build, compiled in place of the SDL3 window.cpp:
// no window system, SDL3 or swapchain. Frames render into images of the panel's size and the
// Fb0Presenter copies each into a page of /dev/fb0 and pans to it. The pad is read from its input
// device: MENU ends the run, the rest goes to the game's pad. The handheld is NextUI's $PLATFORM: the
// TrimUI Brick (tg5040) or an Anbernic H700 handheld (h700).
#include "dream/render/vk/window.h"

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace dream::render::vk {

// A handheld's pad, buttons by their evdev codes as labelled on the device (NextUI's own CODE_*), the d-pad on the
// hat; and its vibration motor
struct Handheld {
    const char* platform;  // NextUI's $PLATFORM
    const char* pad;       // the pad's input device, by name
    int a, b, x, y, l1, r1, select, start, l3, r3, menu;
    int l2, r2;            // L2 and R2 as keys, or -1:
    int l2_axis, r2_axis;  // as axes, positive while pressed, or -1
    int stick_x, stick_y;  // the left stick's axes (right and down positive), or -1 for none
    const char* l3_label;  // what L3 and R3 are labelled
    const char* r3_label;
    bool motor_voltage;    // the motor's strength as a voltage; else only on or off
    bool by_position;      // the default layout by position, the Dreamcast's A the bottom button; else by label
};

namespace {
constexpr std::uint32_t kFramesInFlight = 2;

// The Brick: trimui_inputd's pad; L3 and R3 are its FN1 and FN2
constexpr Handheld kBrick{"tg5040", "TRIMUI Player1", BTN_EAST, BTN_SOUTH, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR,
                          BTN_SELECT, BTN_START, BTN_THUMBL, BTN_THUMBR, BTN_MODE, -1, -1, ABS_Z, ABS_RZ, -1, -1,
                          "FN1", "FN2", true, false};
// An H700 handheld: the gpio pad's codes are named other than its buttons (BTN_SOUTH is A, BTN_C Y, BTN_SELECT L2...)
constexpr Handheld kH700{"h700", "ANBERNIC-keys", BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_C, BTN_WEST, BTN_Z,
                         BTN_TL, BTN_TR, BTN_TR2, BTN_MODE, BTN_TL2, BTN_SELECT, BTN_START, -1, -1, ABS_Z, ABS_RX,
                         "L3", "R3", false, true};

// The left stick's radial dead zone, as Deadcast's emulator plays it (its mappings' dead_zone 10)
constexpr float kStickDeadZone = 0.10f;

// an axis's reach either side of its centre, by the device; 0 without it
float axis_reach(int fd, int code) {
    input_absinfo info{};
    if (fd < 0 || code < 0 || ioctl(fd, EVIOCGABS(code), &info) != 0)
        return 0.0f;
    return static_cast<float>(std::max(std::abs(info.minimum), std::abs(info.maximum)));
}

// This one, by $PLATFORM; null for any other
const Handheld* handheld() {
    const char* platform = std::getenv("PLATFORM");
    for (const Handheld* h : {&kBrick, &kH700})
        if (platform && std::strcmp(platform, h->platform) == 0)
            return h;
    return nullptr;
}

int open_pad(const char* wanted) {
    char path[32], name[128];
    for (int i = 0; i < 16; ++i) {
        std::snprintf(path, sizeof path, "/dev/input/event%d", i);
        const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        if (ioctl(fd, EVIOCGNAME(sizeof name), name) >= 0 && std::strcmp(name, wanted) == 0)
            return fd;
        close(fd);
    }
    return -1;
}

bool button(std::uint32_t bits, int code) {
    return code >= BTN_SOUTH && code < BTN_SOUTH + 32 && (bits >> (code - BTN_SOUTH) & 1u);
}

// The pad's inputs, by the labels on the device: what a control can be bound to. MENU is not one: it
// belongs to whatever hosts the game.
enum : std::uint32_t {
    kInA = 1u << 0, kInB = 1u << 1, kInX = 1u << 2, kInY = 1u << 3,
    kInL1 = 1u << 4, kInR1 = 1u << 5, kInL2 = 1u << 6, kInR2 = 1u << 7,
    kInSelect = 1u << 8, kInStart = 1u << 9, kInL3 = 1u << 10, kInR3 = 1u << 11,
    kInUp = 1u << 12, kInDown = 1u << 13, kInLeft = 1u << 14, kInRight = 1u << 15,
};
struct PadInput {
    std::string_view name;
    std::uint32_t bit;
};
// L3 and R3 by either label: the Brick's FN1 and FN2 are the same two inputs
constexpr PadInput kPadInputs[] = {
    {"A", kInA}, {"B", kInB}, {"X", kInX}, {"Y", kInY}, {"L1", kInL1}, {"R1", kInR1}, {"L2", kInL2}, {"R2", kInR2},
    {"SELECT", kInSelect}, {"START", kInStart}, {"L3", kInL3}, {"R3", kInR3}, {"FN1", kInL3}, {"FN2", kInR3},
    {"UP", kInUp}, {"DOWN", kInDown}, {"LEFT", kInLeft}, {"RIGHT", kInRight},
};

// The default layout, L1/L2 and R1/R2 the triggers, the stick unbound. The face buttons by the labels on the device
// (the Brick's), or by position (an H700's): its X Y B A (north, west, south, east) the Dreamcast's Y X A B.
void default_pad_controls(std::uint32_t (&inputs)[kPadControlCount], bool by_position) {
    const auto set = [&inputs](PadControl c, std::uint32_t bits) { inputs[static_cast<unsigned>(c)] = bits; };
    set(PadControl::A, by_position ? kInB : kInA);
    set(PadControl::B, by_position ? kInA : kInB);
    set(PadControl::X, by_position ? kInY : kInX);
    set(PadControl::Y, by_position ? kInX : kInY);
    set(PadControl::Start, kInStart);
    set(PadControl::Up, kInUp);
    set(PadControl::Down, kInDown);
    set(PadControl::Left, kInLeft);
    set(PadControl::Right, kInRight);
    set(PadControl::LeftTrigger, kInL1 | kInL2);
    set(PadControl::RightTrigger, kInR1 | kInR2);
}

// The vibration motor, as NextUI's PLAT_setRumble drives it. The Brick's: strength as the driver's voltage (0.5 to
// 3.3 V, in microvolts), on and off by GPIO 227 (exported by NextUI). An H700's: only on or off, by its power chip.
constexpr const char* kRumblePower = "/sys/class/gpio/gpio227/value";
constexpr const char* kRumbleVoltage = "/sys/class/motor/voltage";
constexpr int kRumbleMinUv = 500000, kRumbleMaxUv = 3300000;
constexpr const char* kRumbleSwitch = "/sys/class/power_supply/axp2202-battery/moto";

void write_int(const char* path, int value) noexcept {
    const int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return;
    char text[16];
    const int n = std::snprintf(text, sizeof text, "%d", value);
    if (write(fd, text, static_cast<std::size_t>(n)) != n) {
        // nothing to do: the motor just does not run
    }
    close(fd);
}

int read_int(const char* path) noexcept {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    char text[16] = {};
    const ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    return n > 0 ? std::atoi(text) : -1;
}
}  // namespace

void Window::pump_events(int timeout_ms) {
    // Nothing to pump: poll() reads the pad itself. The caller only waits for the run to end, so
    // a coarse sleep keeps it off the CPU.
    (void)timeout_ms;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

Window::~Window() {
    destroy();
}

bool Window::create(const char* title, int width, int height) {
    (void)title, (void)width, (void)height;  // the panel's size, always
    hand_ = handheld();
    if (!hand_) {
        const char* platform = std::getenv("PLATFORM");
        error_ = std::string("not a handheld this build knows (PLATFORM=") + (platform ? platform : "") + ")";
        return false;
    }
    if (!ctx_.create({})) {
        error_ = ctx_.error();
        return false;
    }
    fb0_ = Fb0Presenter::create(ctx_, error_);
    if (!fb0_)
        return false;

    VkCommandPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = ctx_.queue_family();
    vkCreateCommandPool(ctx_.device(), &pci, nullptr, &pool_);
    cmds_.resize(kFramesInFlight);
    VkCommandBufferAllocateInfo cai{};
    cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cai.commandPool = pool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = kFramesInFlight;
    vkAllocateCommandBuffers(ctx_.device(), &cai, cmds_.data());
    fences_.resize(kFramesInFlight);
    for (std::uint32_t i = 0; i < kFramesInFlight; ++i) {
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(ctx_.device(), &fci, nullptr, &fences_[i]);
    }
    fb0_pages_.assign(kFramesInFlight, 0);
    probe_.create(ctx_);

    input_fd_ = open_pad(hand_->pad);
    if (input_fd_ < 0)
        std::fprintf(stderr, "window: no pad (%s); the game gets no input\n", hand_->pad);
    stick_reach_x_ = axis_reach(input_fd_, hand_->stick_x);
    stick_reach_y_ = axis_reach(input_fd_, hand_->stick_y);
    // The motor off, in case an earlier run left it on; the Brick's voltage as NextUI set it, to restore on exit.
    if (hand_->motor_voltage) {
        write_int(kRumblePower, 0);
        rumble_found_uv_ = read_int(kRumbleVoltage);
    } else {
        write_int(kRumbleSwitch, 0);
    }
    set_bindings(Bindings::defaults());
    default_pad_controls(pad_inputs_, hand_->by_position);
    return create_swapchain();
}

std::string Window::present_path() const {
    return "fb0";
}

VkPresentModeKHR Window::choose_present_mode() const {
    return VK_PRESENT_MODE_FIFO_KHR;  // the pan waits for the vblank
}

bool Window::create_swapchain() {
    extent_ = fb0_->extent();
    format_ = VK_FORMAT_B8G8R8A8_UNORM;  // fb0's own layout
    fb0_targets_.clear();
    images_.clear();
    for (std::uint32_t i = 0; i < kFramesInFlight; ++i) {
        auto img = std::make_unique<AttachmentImage>();
        if (!img->create(ctx_, format_, extent_,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT)) {
            error_ = "could not create the frame images";
            return false;
        }
        images_.push_back(img->image());
        fb0_targets_.push_back(std::move(img));
    }
    return create_targets(kFramesInFlight);
}

bool Window::create_vulkan_swapchain(std::uint32_t& count) {
    count = 0;
    return false;  // never: there is no surface
}

// The render pass, depth buffer and framebuffers over the frame images. As window.cpp's, except
// that a finished frame is left ready to be copied into fb0, not presented.
bool Window::create_targets(std::uint32_t count) {
    depth_format_ = pick_depth_format(ctx_.physical_device());
    if (depth_format_ == VK_FORMAT_UNDEFINED) {
        error_ = "no supported depth format";
        return false;
    }
    if (!depth_.create(ctx_, depth_format_, extent_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT)) {
        error_ = "could not create the depth buffer";
        return false;
    }

    VkAttachmentDescription attachments[2]{};
    attachments[0].format = format_;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    attachments[1].format = depth_format_;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colour_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colour_ref;
    subpass.pDepthStencilAttachment = &depth_ref;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // The copy into fb0 reads the colour after the pass has written it.
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo rci{};
    rci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rci.attachmentCount = 2;
    rci.pAttachments = attachments;
    rci.subpassCount = 1;
    rci.pSubpasses = &subpass;
    rci.dependencyCount = 2;
    rci.pDependencies = deps;
    vkCreateRenderPass(ctx_.device(), &rci, nullptr, &render_pass_);

    framebuffers_.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkImageView fb_attachments[2] = {fb0_targets_[i]->view(), depth_.view()};
        VkFramebufferCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fci.renderPass = render_pass_;
        fci.attachmentCount = 2;
        fci.pAttachments = fb_attachments;
        fci.width = extent_.width;
        fci.height = extent_.height;
        fci.layers = 1;
        vkCreateFramebuffer(ctx_.device(), &fci, nullptr, &framebuffers_[i]);
    }
    return true;
}

void Window::destroy_swapchain() {
    if (!ctx_.device())
        return;
    vkDeviceWaitIdle(ctx_.device());
    for (VkFramebuffer f : framebuffers_) vkDestroyFramebuffer(ctx_.device(), f, nullptr);
    framebuffers_.clear();
    images_.clear();
    fb0_targets_.clear();
    depth_.destroy();
    if (render_pass_) {
        vkDestroyRenderPass(ctx_.device(), render_pass_, nullptr);
        render_pass_ = VK_NULL_HANDLE;
    }
}

bool Window::recreate_swapchain() {
    return true;  // the panel never changes size
}

void Window::refresh_devices() {
    devices_.clear();
    if (input_fd_ >= 0)
        devices_.push_back(hand_->pad);
}

void Window::set_bindings(const Bindings& b) {
    bindings_ = b;  // kept for the launcher; the pad's layout here is set_pad_control's
}

bool Window::set_pad_control(std::string_view key, std::string_view inputs) {
    PadControl control;
    if (!pad_control_from_key(key, control))
        return false;
    std::uint32_t bits = 0;
    while (inputs != "NONE" && !inputs.empty()) {
        const std::size_t comma = inputs.find(',');
        const std::string_view name = inputs.substr(0, comma);
        inputs = comma == std::string_view::npos ? std::string_view{} : inputs.substr(comma + 1);
        const PadInput* input = std::find_if(std::begin(kPadInputs), std::end(kPadInputs),
                                             [name](const PadInput& in) { return in.name == name; });
        if (input == std::end(kPadInputs))
            return false;
        bits |= input->bit;
    }
    pad_inputs_[static_cast<unsigned>(control)] = bits;
    return true;
}

void Window::begin_capture() noexcept {}
void Window::cancel_capture() noexcept {}
bool Window::take_capture(Binding& out, bool& cancelled) noexcept {
    (void)out;
    cancelled = true;
    return false;
}

void Window::pixel_size(int& w, int& h) const noexcept {
    w = static_cast<int>(extent_.width);
    h = static_cast<int>(extent_.height);
}

bool Window::poll() {
    if (input_fd_ >= 0) {
        input_event ev;
        while (read(input_fd_, &ev, sizeof ev) == static_cast<ssize_t>(sizeof ev)) {
            if (ev.type == EV_KEY && ev.code >= BTN_SOUTH && ev.code < BTN_SOUTH + 32) {
                const std::uint32_t bit = 1u << (ev.code - BTN_SOUTH);
                input_buttons_ = ev.value ? input_buttons_ | bit : input_buttons_ & ~bit;
            } else if (ev.type == EV_ABS) {
                if (ev.code == ABS_HAT0X)
                    input_hat_x_ = ev.value;
                else if (ev.code == ABS_HAT0Y)
                    input_hat_y_ = ev.value;
                else if (ev.code == hand_->l2_axis)
                    input_l2_ = ev.value;
                else if (ev.code == hand_->r2_axis)
                    input_r2_ = ev.value;
                else if (ev.code == hand_->stick_x)
                    input_stick_x_ = ev.value;
                else if (ev.code == hand_->stick_y)
                    input_stick_y_ = ev.value;
            }
        }
    }
    const Handheld& h = *hand_;
    // MENU: back to NextUI, unless an overlay owns it (Deadcast's menu)
    if (escape_quits_ && button(input_buttons_, h.menu))
        running_ = false;
    // The motor's time up, or the game no longer getting the pad (a menu over it, the run ending).
    if (rumble_on_ && (!running_ || game_input_blocked_ || std::chrono::steady_clock::now() >= rumble_until_))
        rumble_off();
    // The game's pad: each control held while any of the inputs driving it is.
    const auto in = [](bool down, std::uint32_t bit) { return down ? bit : 0u; };
    const std::uint32_t held =
        in(button(input_buttons_, h.a), kInA) | in(button(input_buttons_, h.b), kInB) |
        in(button(input_buttons_, h.x), kInX) | in(button(input_buttons_, h.y), kInY) |
        in(button(input_buttons_, h.l1), kInL1) | in(button(input_buttons_, h.r1), kInR1) |
        in(h.l2 >= 0 ? button(input_buttons_, h.l2) : input_l2_ > 0, kInL2) |
        in(h.r2 >= 0 ? button(input_buttons_, h.r2) : input_r2_ > 0, kInR2) |
        in(button(input_buttons_, h.select), kInSelect) | in(button(input_buttons_, h.start), kInStart) |
        in(button(input_buttons_, h.l3), kInL3) | in(button(input_buttons_, h.r3), kInR3) |
        in(input_hat_y_ < 0, kInUp) | in(input_hat_y_ > 0, kInDown) |
        in(input_hat_x_ < 0, kInLeft) | in(input_hat_x_ > 0, kInRight);
    // The handheld's left stick, where it has one: the Dreamcast pad's stick, always, as Deadcast's emulator plays it. A
    // radial dead zone, each axis rescaled from the zone's edge.
    float stick[kPadControlCount] = {};
    if (stick_reach_x_ > 0.0f && stick_reach_y_ > 0.0f) {
        const float x = std::clamp(static_cast<float>(input_stick_x_) / stick_reach_x_, -1.0f, 1.0f);
        const float y = std::clamp(static_cast<float>(input_stick_y_) / stick_reach_y_, -1.0f, 1.0f);
        const float r = std::sqrt(x * x + y * y);
        if (r >= kStickDeadZone && r > 0.0f) {
            const auto rescaled = [r](float v) {
                const float n = std::abs(v), zone = n * kStickDeadZone / r;
                return std::min(1.0f, (n - zone) / (1.0f - zone));
            };
            stick[static_cast<unsigned>(x < 0.0f ? PadControl::StickLeft : PadControl::StickRight)] = rescaled(x);
            stick[static_cast<unsigned>(y < 0.0f ? PadControl::StickUp : PadControl::StickDown)] = rescaled(y);
        }
    }
    for (unsigned i = 0; i < kPadControlCount; ++i) {
        const bool bound = (pad_inputs_[i] & held) != 0;
        const float value = bound ? 1.0f : stick[i];
        const bool on = value > 0.0f;
        const bool was = pad_held_[0][i];
        pad_held_[0][i] = on;
        pad_pressed_[0][i] = on && !was;
        pad_value_[0][i] = value;
    }
    return running_;
}

void Window::set_corner(const std::uint32_t* bgra, std::uint32_t width, std::uint32_t height) {
    if (fb0_)
        fb0_->set_corner(bgra, width, height);
}

float Window::refresh_rate() const noexcept {
    return fb0_ ? fb0_->refresh_hz() : 0.0f;
}

bool Window::vblank_grid(std::chrono::steady_clock::time_point& vblank,
                         std::chrono::nanoseconds& period) const noexcept {
    (void)vblank;
    (void)period;
    return false;
}

void Window::set_fullscreen(bool on) noexcept {
    fullscreen_ = on;  // always the whole panel
}

bool Window::pad_held(PadControl c) const noexcept {
    return !game_input_blocked_ && pad_held_[0][static_cast<unsigned>(c)];
}

bool Window::pad_pressed(PadControl c) const noexcept {
    return !game_input_blocked_ && pad_pressed_[0][static_cast<unsigned>(c)];
}

float Window::pad_value(PadControl c) const noexcept {
    return game_input_blocked_ ? 0.0f : pad_value_[0][static_cast<unsigned>(c)];
}

bool Window::pad_held(unsigned player, PadControl c) const noexcept {
    return !game_input_blocked_ && player < kMaxPlayers && pad_held_[player][static_cast<unsigned>(c)];
}

float Window::pad_value(unsigned player, PadControl c) const noexcept {
    return (!game_input_blocked_ && player < kMaxPlayers) ? pad_value_[player][static_cast<unsigned>(c)]
                                                          : 0.0f;
}

// The handheld's motor for player 1, the strength scaled by rumble_scale onto the driver's voltage
// range (an H700's motor: on at any strength). Called on the guest's thread, as is poll(), which stops it when its
// time is up.
void Window::rumble(unsigned player, float strength, unsigned ms) noexcept {
    if (player != 0 || !hand_)
        return;
    const float s = std::clamp(strength * rumble_scale, 0.0f, 1.0f);
    if (s <= 0.0f || ms == 0) {
        rumble_off();
        return;
    }
    if (!hand_->motor_voltage) {
        if (!rumble_on_) {
            write_int(kRumbleSwitch, 1);
            rumble_on_ = true;
        }
        rumble_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        return;
    }
    const int uv = kRumbleMinUv + static_cast<int>(s * static_cast<float>(kRumbleMaxUv - kRumbleMinUv));
    if (uv != rumble_uv_) {
        write_int(kRumbleVoltage, uv);
        rumble_uv_ = uv;
    }
    if (!rumble_on_) {
        write_int(kRumblePower, 1);
        rumble_on_ = true;
    }
    rumble_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
}

void Window::rumble_off() noexcept {
    if (!rumble_on_)
        return;
    write_int(hand_ && !hand_->motor_voltage ? kRumbleSwitch : kRumblePower, 0);
    rumble_on_ = false;
}

bool Window::held(Control c) const noexcept {
    return held_[static_cast<unsigned>(c)];
}

bool Window::pressed(Control c) const noexcept {
    return pressed_[static_cast<unsigned>(c)];
}

bool Window::begin_frame(std::uint32_t& image_index, VkCommandBuffer& cmd) {
    if (!fb0_ || images_.empty())
        return false;
    // This slot's last frame is on screen (or replaced there) before its image is drawn again.
    fb0_->wait_slot(frame_);
    vkWaitForFences(ctx_.device(), 1, &fences_[frame_], VK_TRUE, UINT64_MAX);
    vkResetFences(ctx_.device(), 1, &fences_[frame_]);
    image_index = frame_;
    cmd = cmds_[frame_];
    // The sample this slot's probe recorded, its frame finished now that the fence has passed.
    const std::uint8_t* sample = nullptr;
    if (unsigned w = 0, h = 0; probe_.read(frame_, sample, w, h)) {
        std::lock_guard<std::mutex> lock(sample_mutex_);
        sample_.assign(sample, sample + static_cast<std::size_t>(w) * h * 4);
        sample_w_ = w, sample_h_ = h, sample_new_ = true;
    }
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return true;
}

// The rendered frame goes straight into the next page in one blit, which scales it and turns its
// RGBA into fb0's BGRA.
bool Window::blits() const noexcept {
    return fb0_ && fb0_->can_blit();
}

void Window::blit_frame(VkCommandBuffer cmd, VkImage src, VkExtent2D size, bool smooth) {
    fb0_->record_blit(cmd, src, size, smooth ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, fb0_pages_[frame_]);
    fb0_blitted_ = true;
    if (sampling_.load(std::memory_order_relaxed))
        probe_.record(cmd, src, size, frame_);
}

// The frame's copy into the next page goes into its own submission; the present thread pans once
// the fence says the page holds it, and the game goes on meanwhile.
bool Window::end_frame(std::uint32_t image_index) {
    VkCommandBuffer cmd = cmds_[frame_];
    if (!fb0_blitted_) {
        // The render pass's own dependency should order its colour writes before this copy, but the
        // Brick's PowerVR driver does not keep it: the first frame drawn through the frame image after
        // fast-path frames reached the screen with the image's earlier contents (garbage at first,
        // the last menu after; a menu opening over a game at 1024x768). An explicit barrier does.
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = images_[image_index];
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &b);
        fb0_->record_copy(cmd, images_[image_index], fb0_pages_[frame_]);
        if (sampling_.load(std::memory_order_relaxed))
            probe_.record(cmd, images_[image_index], extent_, frame_);
    }
    fb0_blitted_ = false;
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    if (vkQueueSubmit(ctx_.queue(), 1, &si, fences_[frame_]) != VK_SUCCESS) {
        error_ = "vkQueueSubmit failed";
        return false;
    }
    fb0_->queue(frame_, fences_[frame_], fb0_pages_[frame_]);
    frame_ = (frame_ + 1) % kFramesInFlight;
    return true;
}

Leds* Window::leds() noexcept {
    return leds_.available() ? &leds_ : nullptr;
}

bool Window::can_sample_frames() const noexcept {
    return probe_.ready();
}

void Window::sample_frames(bool on) noexcept {
    sampling_.store(on && probe_.ready(), std::memory_order_relaxed);
}

bool Window::frame_sample(std::vector<std::uint8_t>& rgba, unsigned& width, unsigned& height) {
    std::lock_guard<std::mutex> lock(sample_mutex_);
    if (!sample_new_)
        return false;
    rgba.swap(sample_);
    width = sample_w_, height = sample_h_;
    sample_new_ = false;
    return true;
}

void Window::destroy() {
    leds_.close();  // the LEDs given back as they were
    sampling_.store(false, std::memory_order_relaxed);
    probe_.destroy();
    rumble_off();
    if (rumble_uv_ != 0 && rumble_found_uv_ > 0) {
        write_int(kRumbleVoltage, rumble_found_uv_);
        rumble_uv_ = 0;
    }
    if (ctx_.device()) {
        vkDeviceWaitIdle(ctx_.device());
        destroy_swapchain();
        fb0_.reset();  // NextUI's page shown again
        for (VkFence f : fences_) vkDestroyFence(ctx_.device(), f, nullptr);
        fences_.clear();
        if (pool_) {
            vkDestroyCommandPool(ctx_.device(), pool_, nullptr);
            pool_ = VK_NULL_HANDLE;
        }
    }
    ctx_.destroy();
    if (input_fd_ >= 0) {
        close(input_fd_);
        input_fd_ = -1;
    }
    devices_.clear();
}

std::string default_bindings_path() {
    return {};  // the pad's layout comes from whatever hosts the game (set_pad_control)
}

}  // namespace dream::render::vk
