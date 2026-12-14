top = '.'
out = 'build'

def options(ctx):
    ctx.load('pebble_sdk')

def configure(ctx):
    ctx.load('pebble_sdk')

def build(ctx):
    ctx.load('pebble_sdk')
    binaries = []
    original = ctx.env
    for platform in original.TARGET_PLATFORMS:
        ctx.env = ctx.all_envs[platform]
        ctx.set_group(ctx.env.PLATFORM_NAME)
        elf = ctx.env.BUILD_DIR + '/pebble-app.elf'
        ctx.pbl_build(source=ctx.path.ant_glob('src/c/**/*.c'), target=elf, bin_type='app')
        binaries.append({'platform': platform, 'app_elf': elf})
    ctx.env = original
    ctx.set_group('bundle')
    ctx.pbl_bundle(binaries=binaries, js=ctx.path.ant_glob('src/pkjs/**/*.js'),
                   js_entry_file='src/pkjs/index.js')
