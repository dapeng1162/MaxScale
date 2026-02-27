FROM mcr.microsoft.com/devcontainers/cpp:debian-12
USER root

# Debian 12 使用 deb822 格式 (.sources 文件)，不是传统的 .list 格式
# 直接替换 /etc/apt/sources.list.d/debian.sources
RUN rm -f /etc/apt/sources.list.d/debian.sources && \
    mkdir -p /etc/apt/sources.list.d && \
    cat > /etc/apt/sources.list <<'EOF'
# Debian 12 (bookworm) - 清华源
deb https://mirrors.tuna.tsinghua.edu.cn/debian/ bookworm main contrib non-free non-free-firmware
deb https://mirrors.tuna.tsinghua.edu.cn/debian/ bookworm-updates main contrib non-free non-free-firmware
deb https://mirrors.tuna.tsinghua.edu.cn/debian/ bookworm-backports main contrib non-free non-free-firmware
deb https://mirrors.tuna.tsinghua.edu.cn/debian-security/ bookworm-security main contrib non-free non-free-firmware
EOF

# 更新并安装额外工具
RUN apt-get update && apt-get install -y \
    lldb \
    ccache \
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

# 安装 C++ 开发工具链
RUN apt-get update && apt-get install -y \
    build-essential \
    gcc g++ gdb \
    cmake ninja-build \
    llvm clang lldb \
    libstdc++-12-dev \
    pkg-config \
    # 常用库开发包
    libssl-dev \
    libcurl4-openssl-dev \
    libz-dev \
    # 工具
    git git-lfs \
    curl wget \
    vim nano \
    htop \
    # 清理
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

# 配置 pip 使用清华源（如需 Python 工具）
RUN pip3 config set global.index-url https://pypi.tuna.tsinghua.edu.cn/simple || true

# 设置环境变量
ENV CC=gcc
ENV CXX=g++
ENV DEBIAN_FRONTEND=noninteractive

# 工作目录权限
RUN mkdir -p /workspaces && chown -R vscode:vscode /workspaces